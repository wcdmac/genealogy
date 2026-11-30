// agent 可写接口：person 字段补丁 + stdin 批处理。
// 设计约束：① 所有写入仍走 service 层，保留乐观锁与领域不变量；
//           ② 补丁字段与 show --format json 同构，agent 可"读-改-写"闭环；
//           ③ 批处理单条失败不中断，逐条回报退出码，便于 agent 自纠。

#include "cmd_agent.hpp"

#include "cli_util.hpp"
#include "patch_util.hpp"

#include <cxxopts.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <genealogy/error.hpp>
#include <genealogy/model/genealogy_date.hpp>
#include <genealogy/model/person.hpp>
#include <genealogy/repository/database.hpp>
#include <genealogy/service/person_service.hpp>

// main.cpp 的 run() 具外部链接（cli/tests/test_cli.cpp 同款声明）。
int run(std::vector<std::string> raw_args);

namespace genea_cli {
namespace {

using namespace genealogy;

int usage(const std::string& msg) {
  std::cerr << "用法错误: " << msg << "\n";
  return 2;
}

// 把补丁应用到当前实体。只碰白名单字段；未知字段一律拒绝（防拼写错误
// 被静默吞掉，agent 会以为改成功了）。
Result<void> apply_person_patch(Person& p, const nlohmann::json& patch) {
  std::string why;
  if (!reject_locked_fields(patch, {"id", "created_at", "updated_at"}, why))
    return invalid_argument(why);
  if (!check_allowed_fields(
          patch,
          {"family_name", "given_name", "branch_id", "courtesy_name",
           "art_name", "posthumous_title", "alias", "gender", "birth_order",
           "generation_no", "is_heir", "is_living", "privacy_level",
           "birth_date", "death_date", "birth_place_id", "death_place_id",
           "burial_place_id", "biography", "father_id", "mother_id",
           "portrait_attachment_id", "note", "rev"},
          why))
    return invalid_argument(why);

  if (!take_required_string(patch, "family_name", p.family_name, why))
    return invalid_argument(why);
  if (!take_required_string(patch, "given_name", p.given_name, why))
    return invalid_argument(why);

  // optional 成员地址必须显式给出，逐一赋值。
  if (!take_optional(patch, "branch_id", p.branch_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "courtesy_name", p.courtesy_name, why)) return invalid_argument(why);
  if (!take_optional(patch, "art_name", p.art_name, why)) return invalid_argument(why);
  if (!take_optional(patch, "posthumous_title", p.posthumous_title, why)) return invalid_argument(why);
  if (!take_optional(patch, "alias", p.alias, why)) return invalid_argument(why);
  if (!take_optional(patch, "biography", p.biography, why)) return invalid_argument(why);
  if (!take_optional(patch, "father_id", p.father_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "mother_id", p.mother_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "birth_place_id", p.birth_place_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "death_place_id", p.death_place_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "burial_place_id", p.burial_place_id, why)) return invalid_argument(why);
  if (!take_optional(patch, "portrait_attachment_id", p.portrait_attachment_id, why))
    return invalid_argument(why);
  if (!take_optional(patch, "note", p.note, why)) return invalid_argument(why);

  if (!take_optional(patch, "birth_order", p.birth_order, why)) return invalid_argument(why);
  if (!take_optional(patch, "generation_no", p.generation_no, why)) return invalid_argument(why);

  for (const char* key : {"is_heir", "is_living"}) {
    const auto it = patch.find(key);
    if (it == patch.end()) continue;
    if (!it->is_boolean()) return invalid_argument(std::string(key) + " 必须是布尔值");
    const bool v = it->get<bool>();
    if (std::string(key) == "is_heir") p.is_heir = v;
    else p.is_living = v;
  }

  if (const auto it = patch.find("gender"); it != patch.end() && !it->is_null()) {
    if (!it->is_string()) return invalid_argument("gender 必须是字符串");
    auto g = gender_from_string(it->get<std::string>());
    if (!g) return g.error();
    p.gender = *g;
  }
  if (const auto it = patch.find("privacy_level"); it != patch.end() && !it->is_null()) {
    if (!it->is_string()) return invalid_argument("privacy_level 必须是字符串");
    auto level = privacy_from_string(it->get<std::string>());
    if (!level) return level.error();
    p.privacy = *level;
  }

  if (const auto it = patch.find("birth_date"); it != patch.end()) {
    if (it->is_null()) {
      p.birth_date = GenealogyDate{};
    } else {
      auto d = GenealogyDate::from_json(*it);
      if (!d) return d.error();
      p.birth_date = *d;
    }
  }
  if (const auto it = patch.find("death_date"); it != patch.end()) {
    if (it->is_null()) {
      p.death_date.reset();
    } else {
      auto d = GenealogyDate::from_json(*it);
      if (!d) return d.error();
      p.death_date = *d;
    }
  }
  return {};
}

// 捕获一次命令执行的 stdout/stderr，供批处理组装结果；RAII 保证异常时也恢复。
class StreamCapture {
 public:
  StreamCapture()
      : old_out_(std::cout.rdbuf(out_.rdbuf())),
        old_err_(std::cerr.rdbuf(err_.rdbuf())) {}
  ~StreamCapture() {
    std::cout.rdbuf(old_out_);
    std::cerr.rdbuf(old_err_);
  }
  StreamCapture(const StreamCapture&) = delete;
  StreamCapture& operator=(const StreamCapture&) = delete;
  std::string out() const { return out_.str(); }
  std::string err() const { return err_.str(); }

 private:
  std::ostringstream out_;
  std::ostringstream err_;
  std::streambuf* old_out_;
  std::streambuf* old_err_;
};

bool parse_argv_item(const nlohmann::json& item, std::vector<std::string>& argv,
                     std::optional<std::string>& id, std::string& why) {
  const nlohmann::json* av = nullptr;
  if (item.is_array()) {
    av = &item;
  } else if (item.is_object()) {
    if (const auto it = item.find("id"); it != item.end() && it->is_string())
      id = it->get<std::string>();
    const auto it = item.find("argv");
    if (it == item.end() || !it->is_array()) {
      why = "条目缺少 argv 数组";
      return false;
    }
    av = &*it;
  } else {
    why = "条目必须是字符串数组或 {id, argv} 对象";
    return false;
  }
  for (const auto& a : *av) {
    if (!a.is_string()) {
      why = "argv 元素必须是字符串";
      return false;
    }
    argv.push_back(a.get<std::string>());
  }
  if (argv.empty()) {
    why = "argv 不能为空";
    return false;
  }
  return true;
}

}  // namespace

int cmd_person_update(const std::vector<std::string>& args,
                      const std::string& db_path, const std::string& format) {
  cxxopts::Options opts("genea person update", "人物字段补丁更新（需 rev）");
  opts.add_options()
      ("id", "人物 ID", cxxopts::value<std::string>())
      ("json", "字段补丁 JSON 对象（与 person show --format json 同构）",
       cxxopts::value<std::string>())
      ("rev", "期望版本号（也可写在补丁 rev 字段）",
       cxxopts::value<std::int64_t>());
  opts.parse_positional({"id"});
  const auto r = parse_args(opts, args);
  if (!r.count("id")) return usage("genea person update <id> --json '<patch>'");
  if (!r.count("json")) return usage("person update 必须提供 --json 补丁对象");

  auto patch = nlohmann::json::parse(r["json"].as<std::string>(), nullptr, false);
  if (patch.is_discarded() || !patch.is_object())
    return usage("--json 必须是合法 JSON 对象");

  std::int64_t expected_rev = -1;
  if (r.count("rev")) {
    expected_rev = r["rev"].as<std::int64_t>();
  } else if (const auto it = patch.find("rev");
             it != patch.end() && !it->is_null()) {
    if (!it->is_number_integer()) return usage("补丁 rev 必须是整数");
    expected_rev = it->get<std::int64_t>();
  }
  if (expected_rev < 0)
    return usage("person update 必须提供 rev（--rev 或补丁 rev 字段）");

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  PersonService svc(*db);
  const std::string id = r["id"].as<std::string>();
  auto got = svc.get_person(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }

  Person p = *got;
  // Result<void>::operator bool() 语义为 has_value()：成功为 true。
  auto patched = apply_person_patch(p, patch);
  if (!patched) {
    print_error(patched.error());
    return exit_code_for(patched.error());
  }
  p.rev = expected_rev;

  auto updated = svc.update_person(p);
  if (!updated) {
    print_error(updated.error());
    return exit_code_for(updated.error());
  }
  if (format == "json") {
    std::cout << to_json(*updated).dump(2) << "\n";
  } else {
    std::cout << "已更新: " << updated->id << "\t" << updated->family_name
              << updated->given_name << "\trev=" << updated->rev << "\n";
  }
  return 0;
}

int run_batch(const std::string& input_path, const std::string& db_path,
              const std::string& format, bool stop_on_error,
              const std::string& actor, const std::string& reason) {
  if (format != "text" && format != "json")
    return usage("--format 仅支持 text|json");
  std::string text;
  if (input_path == "-") {
    text.assign(std::istreambuf_iterator<char>(std::cin),
                std::istreambuf_iterator<char>());
  } else {
    std::ifstream in(input_path, std::ios::binary);
    if (!in) return usage("无法读取 --input 文件: " + input_path);
    text.assign(std::istreambuf_iterator<char>(in),
                std::istreambuf_iterator<char>());
  }

  auto doc = nlohmann::json::parse(text, nullptr, false);
  if (doc.is_discarded() || !doc.is_array())
    return usage("--input 内容必须是 JSON 命令数组");

  nlohmann::json results = nlohmann::json::array();
  bool any_failed = false;
  for (std::size_t i = 0; i < doc.size(); ++i) {
    std::vector<std::string> argv;
    std::optional<std::string> id;
    std::string why;
    if (!parse_argv_item(doc[i], argv, id, why)) {
      nlohmann::ordered_json bad;
      bad["index"] = static_cast<int>(i);
      bad["exit_code"] = 2;
      bad["stderr"] = why;
      results.push_back(bad);
      any_failed = true;
      if (stop_on_error) break;
      continue;
    }

    // 全局 --db 注入到每条（条目自带则保留），保证 agent 不必重复指定。
    if (!db_path.empty() &&
        std::find(argv.begin(), argv.end(), "--db") == argv.end()) {
      argv.insert(argv.begin(), {"--db", db_path});
    }
    // --format 同样注入：agent 传 --format json 时每条应拿到结构化输出，
    // 而不是各自回落到 text 再把整段塞进 stdout 字符串。
    if (std::find(argv.begin(), argv.end(), "--format") == argv.end()) {
      argv.insert(argv.begin(), {"--format", format});
    }
    // actor/reason 只注入支持它们的事件写命令；给其他命令注入会被
    // 子命令解析器当作未知选项而失败。
    const bool event_write =
        std::find(argv.begin(), argv.end(), "event") != argv.end() &&
        (std::find(argv.begin(), argv.end(), "update") != argv.end() ||
         std::find(argv.begin(), argv.end(), "remove") != argv.end() ||
         std::find(argv.begin(), argv.end(), "revert") != argv.end());
    if (event_write) {
      if (!actor.empty() &&
          std::find(argv.begin(), argv.end(), "--actor") == argv.end()) {
        argv.insert(argv.end(), {"--actor", actor});
      }
      if (!reason.empty() &&
          std::find(argv.begin(), argv.end(), "--reason") == argv.end()) {
        argv.insert(argv.end(), {"--reason", reason});
      }
    }

    nlohmann::ordered_json res;
    res["index"] = static_cast<int>(i);
    if (id) res["id"] = *id;
    res["argv"] = argv;

    // 禁止嵌套批处理：否则内层会再次读 stdin，导致不可预期的消耗。
    if (std::find(argv.begin(), argv.end(), "--input") != argv.end()) {
      res["exit_code"] = 2;
      res["stderr"] = "批处理条目不允许嵌套 --input";
      results.push_back(res);
      any_failed = true;
      if (stop_on_error) break;
      continue;
    }

    int rc = 0;
    std::string out;
    std::string err;
    {
      StreamCapture cap;
      rc = run(argv);
      out = cap.out();
      err = cap.err();
    }
    res["exit_code"] = rc;
    auto parsed = nlohmann::json::parse(out, nullptr, false);
    if (!parsed.is_discarded()) {
      res["output"] = parsed;
    } else if (!out.empty()) {
      res["stdout"] = out;
    }
    if (!err.empty()) res["stderr"] = err;
    results.push_back(res);

    if (rc != 0) {
      any_failed = true;
      if (stop_on_error) break;
    }
  }

  // 批处理恒输出结构化结果，与全局 --format 无关。
  std::cout << results.dump(2) << "\n";
  return any_failed ? 1 : 0;
}

}  // namespace genea_cli
