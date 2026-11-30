// CLI 门禁测试：命令分派与帮助文本一致性。
// 历史上 7 处编译错误（字符串内嵌换行、未声明变量、缺失服务调用）
// 从未被任何目标编译拦截——cli 此前没有测试目标。本文件把 main.cpp
// 的 run() 编进测试二进制，任何翻译单元的编译错误都会让构建变红。

#include <catch2/catch_all.hpp>

#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// main.cpp 中 run() 具外部链接（匿名命名空间于 :954 结束），此处声明。
int run(std::vector<std::string> raw_args);

namespace {

struct RunResult {
  int rc = 0;
  std::string out;
  std::string err;
};

// 捕获一次 run() 的 stdout/stderr，供 JSON 断言使用。
RunResult capture_run(std::vector<std::string> args) {
  std::ostringstream so;
  std::ostringstream se;
  auto* old_out = std::cout.rdbuf(so.rdbuf());
  auto* old_err = std::cerr.rdbuf(se.rdbuf());
  int rc = 0;
  try {
    rc = run(std::move(args));
  } catch (...) {
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    throw;
  }
  std::cout.rdbuf(old_out);
  std::cerr.rdbuf(old_err);
  return {rc, so.str(), se.str()};
}

std::string temp_db(const std::string& name) {
  const auto p = std::filesystem::temp_directory_path() / name;
  std::error_code ec;
  std::filesystem::remove(p, ec);
  return p.string();
}

}  // namespace

TEST_CASE("CLI：帮助命令可达且退出码 0") {
  const int rc = run({"--help"});
  REQUIRE(rc == 0);
}

TEST_CASE("CLI：未知命令返回用法错误 2") {
  const int rc = run({"definitely-not-a-command"});
  REQUIRE(rc == 2);
}

TEST_CASE("CLI：date 命令不依赖数据库") {
  const int rc = run({"date", "convert", "2024-01-01"});
  REQUIRE(rc == 0);
}

TEST_CASE("CLI agent：帮助文本列出 update 与批处理入口") {
  const auto h = capture_run({"--help"});
  REQUIRE(h.rc == 0);
  REQUIRE(h.out.find("person   add|update") != std::string::npos);
  REQUIRE(h.out.find("--input -") != std::string::npos);
}

TEST_CASE("CLI agent：person update 补丁与乐观锁") {
  const std::string db = temp_db("genea-agent-person.db");
  REQUIRE(capture_run({"--db", db, "db", "init"}).rc == 0);

  const auto added = capture_run({"--db", db, "--format", "json", "person",
                                  "add", "--family-name", "张", "--given-name",
                                  "三"});
  REQUIRE(added.rc == 0);
  const auto j = nlohmann::json::parse(added.out);
  const std::string id = j["id"].get<std::string>();
  const int rev = j["rev"].get<int>();

  const auto updated = capture_run(
      {"--db", db, "--format", "json", "person", "update", id, "--json",
       R"({"courtesy_name":"元亨","generation_no":5,"rev":)" +
           std::to_string(rev) + "}"});
  REQUIRE(updated.rc == 0);
  const auto u = nlohmann::json::parse(updated.out);
  REQUIRE(u["courtesy_name"] == "元亨");
  REQUIRE(u["generation_no"] == 5);
  REQUIRE(u["rev"] == rev + 1);

  // 陈旧 rev 必须被服务层乐观锁拒绝（退出码 4）。
  const auto stale =
      capture_run({"--db", db, "person", "update", id, "--json",
                   R"({"courtesy_name":"错","rev":)" + std::to_string(rev) + "}"});
  REQUIRE(stale.rc == 4);

  // 未知字段拒绝，避免 agent 拼错字段名却以为改成功。
  const auto typo = capture_run({"--db", db, "person", "update", id, "--json",
                                 R"({"typo_field":1,"rev":2})"});
  REQUIRE(typo.rc == 2);
}

TEST_CASE("CLI agent：无 rev 实体拒绝 rev 补丁") {
  const std::string db = temp_db("genea-agent-place.db");
  REQUIRE(capture_run({"--db", db, "db", "init"}).rc == 0);
  const auto added = capture_run({"--db", db, "--format", "json", "place",
                                  "add", "--name", "宛平"});
  REQUIRE(added.rc == 0);
  const std::string id = nlohmann::json::parse(added.out)["id"].get<std::string>();

  const auto updated = capture_run({"--db", db, "--format", "json", "place",
                                    "update", id, "--json",
                                    R"({"modern_admin":"北京市丰台区"})"});
  REQUIRE(updated.rc == 0);
  const auto u = nlohmann::json::parse(updated.out);
  REQUIRE(u["modern_admin"] == "北京市丰台区");

  const auto with_rev =
      capture_run({"--db", db, "place", "update", id, "--json",
                   R"({"note":"x","rev":1})"});
  REQUIRE(with_rev.rc == 2);
}

TEST_CASE("CLI agent：event update 乐观锁、修订历史与回退") {
  const std::string db = temp_db("genea-agent-event.db");
  REQUIRE(capture_run({"--db", db, "db", "init"}).rc == 0);
  const auto person =
      capture_run({"--db", db, "--format", "json", "person", "add",
                   "--family-name", "张", "--given-name", "三"});
  REQUIRE(person.rc == 0);
  const std::string pid =
      nlohmann::json::parse(person.out)["id"].get<std::string>();

  const auto added = capture_run(
      {"--db", db, "--format", "json", "event", "add", "--subject-type",
       "person", "--subject", pid, "--type", "annotation", "--description",
       "原描述"});
  REQUIRE(added.rc == 0);
  const auto a = nlohmann::json::parse(added.out);
  const std::string id = a["id"].get<std::string>();
  const int rev = a["rev"].get<int>();
  REQUIRE(rev == 1);

  const auto no_rev = capture_run(
      {"--db", db, "event", "update", id, "--json",
       R"({"description":"无版本号"})"});
  REQUIRE(no_rev.rc == 2);

  const auto updated = capture_run(
      {"--db", db, "--actor", "agent-1", "--reason", "据旧谱校订",
       "--format", "json", "event", "update", id, "--rev",
       std::to_string(rev), "--json",
       R"({"description":"校订后描述","type":"residence"})"});
  REQUIRE(updated.rc == 0);
  const auto u = nlohmann::json::parse(updated.out);
  REQUIRE(u["description"] == "校订后描述");
  REQUIRE(u["type"] == "residence");
  REQUIRE(u["created_at"] == a["created_at"]);
  REQUIRE(u["rev"] == rev + 1);

  const auto stale = capture_run(
      {"--db", db, "event", "update", id, "--rev", std::to_string(rev),
       "--json", R"({"description":"并发覆盖"})"});
  REQUIRE(stale.rc == 4);

  // 创建时间锁定；主体换成不存在的 ULID 由服务层拒绝（退出码 3）。
  const auto locked =
      capture_run({"--db", db, "event", "update", id, "--rev",
                   std::to_string(rev + 1), "--json",
                   R"({"created_at":"伪造时间"})"});
  REQUIRE(locked.rc == 2);
  const auto bad = capture_run(
      {"--db", db, "event", "update", id, "--rev", std::to_string(rev + 1),
       "--json", R"({"subject_id":"7ZZZZZZZZZZZZZZZZZZZZZZZZZ"})"});
  REQUIRE(bad.rc == 3);

  const auto history = capture_run(
      {"--db", db, "--format", "json", "event", "history", id});
  REQUIRE(history.rc == 0);
  const auto h = nlohmann::json::parse(history.out);
  REQUIRE(h.size() == 2);
  REQUIRE(h[0]["op"] == "update");
  REQUIRE(h[0]["actor"] == "agent-1");
  REQUIRE(h[0]["reason"] == "据旧谱校订");
  REQUIRE(h[1]["op"] == "baseline");

  const auto reverted = capture_run(
      {"--db", db, "--format", "json", "event", "revert", id, "--to", "2"});
  REQUIRE(reverted.rc == 0);
  const auto rv = nlohmann::json::parse(reverted.out);
  REQUIRE(rv["description"] == "原描述");
  REQUIRE(rv["rev"] == rev + 2);
  const auto history2 = capture_run(
      {"--db", db, "--format", "json", "event", "history", id});
  const auto h2 = nlohmann::json::parse(history2.out);
  REQUIRE(h2.size() == 3);
  REQUIRE(h2[0]["op"] == "restore");

  // 删除也写修订记录并保留；操作者标签必须经 rest 分派传达到位。
  const auto extra = capture_run(
      {"--db", db, "--format", "json", "event", "add", "--subject-type",
       "book", "--subject", "book", "--description", "待删除"});
  REQUIRE(extra.rc == 0);
  const std::string extra_id =
      nlohmann::json::parse(extra.out)["id"].get<std::string>();
  const auto removed = capture_run(
      {"--db", db, "--actor", "agent-2", "event", "remove", extra_id});
  REQUIRE(removed.rc == 0);
  const auto dh = capture_run(
      {"--db", db, "--format", "json", "event", "history", extra_id});
  const auto d = nlohmann::json::parse(dh.out);
  REQUIRE(d[0]["op"] == "delete");
  REQUIRE(d[0]["actor"] == "agent-2");
}

TEST_CASE("CLI agent：stdin 批处理逐条回报退出码") {
  const std::string db = temp_db("genea-agent-batch.db");
  REQUIRE(capture_run({"--db", db, "db", "init"}).rc == 0);

  std::istringstream input(
      R"([["person","list"],["definitely-not-a-command"]])");
  auto* old_in = std::cin.rdbuf(input.rdbuf());
  const auto batched =
      capture_run({"--db", db, "--format", "json", "--input", "-"});
  std::cin.rdbuf(old_in);

  REQUIRE(batched.rc == 1);  // 批次有失败条目
  const auto arr = nlohmann::json::parse(batched.out);
  REQUIRE(arr.is_array());
  REQUIRE(arr.size() == 2);
  REQUIRE(arr[0]["exit_code"] == 0);
  REQUIRE(arr[0].contains("output"));  // --format json 已注入
  REQUIRE(arr[1]["exit_code"] == 2);
}

TEST_CASE("CLI agent：批处理 --stop-on-error 遇错即停") {
  std::istringstream input(
      R"([["definitely-not-a-command"],["date","convert","2024-01-01"]])");
  auto* old_in = std::cin.rdbuf(input.rdbuf());
  const auto batched = capture_run({"--format", "json", "--input", "-",
                                    "--stop-on-error"});
  std::cin.rdbuf(old_in);

  const auto arr = nlohmann::json::parse(batched.out);
  REQUIRE(arr.size() == 1);
  REQUIRE(arr[0]["exit_code"] == 2);
}
