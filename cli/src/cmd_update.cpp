// 实体字段补丁更新：与 person update 同构的 read-modify-write。
// 有 rev 的实体（branch/union）强制乐观锁；无 rev 的实体按服务层现有
// 口径更新，并在补丁里禁止出现 rev（模型无此字段，避免假安全感）。

#include "cmd_update.hpp"

#include "cli_util.hpp"
#include "patch_util.hpp"

#include <cxxopts.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <genealogy/error.hpp>
#include <genealogy/model/branch.hpp>
#include <genealogy/model/citation.hpp>
#include <genealogy/model/document.hpp>
#include <genealogy/model/event.hpp>
#include <genealogy/model/migration.hpp>
#include <genealogy/model/place.hpp>
#include <genealogy/model/source.hpp>
#include <genealogy/model/union.hpp>
#include <genealogy/repository/database.hpp>
#include <genealogy/service/branch_service.hpp>
#include <genealogy/service/citation_service.hpp>
#include <genealogy/service/document_service.hpp>
#include <genealogy/service/event_service.hpp>
#include <genealogy/service/migration_service.hpp>
#include <genealogy/service/place_service.hpp>
#include <genealogy/service/source_service.hpp>
#include <genealogy/service/union_service.hpp>

namespace genea_cli {
namespace {

using namespace genealogy;

int fail(const std::string& why) {
  print_error(invalid_argument(why));
  return 2;
}

// 公共参数解析：位置参数 id + --json 补丁 + 可选 --rev。
bool parse_patch_args(const std::vector<std::string>& args,
                      const std::string& group, bool need_rev, std::string& id,
                      nlohmann::json& patch, std::int64_t& rev, int& rc,
                      std::string* actor = nullptr,
                      std::string* reason = nullptr) {
  cxxopts::Options opts("genea " + group + " update", "字段补丁更新");
  opts.add_options()
      ("id", "记录 ID", cxxopts::value<std::string>())
      ("json", "字段补丁 JSON 对象", cxxopts::value<std::string>())
      ("rev", "期望版本号", cxxopts::value<std::int64_t>())
      ("actor", "操作者标签（自报，非鉴权凭据）",
       cxxopts::value<std::string>())
      ("reason", "变更原因", cxxopts::value<std::string>());
  opts.parse_positional({"id"});
  const auto r = parse_args(opts, args);
  if (!r.count("id") || !r.count("json")) {
    std::cerr << "用法错误: genea " << group
              << " update <id> --json '<patch>'\n";
    rc = 2;
    return false;
  }
  id = r["id"].as<std::string>();
  patch = nlohmann::json::parse(r["json"].as<std::string>(), nullptr, false);
  if (patch.is_discarded() || !patch.is_object()) {
    rc = fail("--json 必须是合法 JSON 对象");
    return false;
  }
  rev = -1;
  if (r.count("rev")) {
    rev = r["rev"].as<std::int64_t>();
  } else if (const auto it = patch.find("rev");
             it != patch.end() && !it->is_null()) {
    if (!it->is_number_integer()) {
      rc = fail("补丁 rev 必须是整数");
      return false;
    }
    rev = it->get<std::int64_t>();
  }
  if (need_rev && rev < 0) {
    rc = fail(group + " update 必须提供 rev（--rev 或补丁 rev 字段）");
    return false;
  }
  if (!need_rev && patch.contains("rev")) {
    rc = fail(group + " 无 rev 字段，补丁不得包含 rev");
    return false;
  }
  if (actor && r.count("actor")) *actor = r["actor"].as<std::string>();
  if (reason && r.count("reason")) *reason = r["reason"].as<std::string>();
  return true;
}

template <typename T>
int emit_update(const Result<T>& got, const std::string& format,
                const std::string& id) {
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  if (format == "json") {
    std::cout << to_json(*got).dump(2) << "\n";
  } else {
    std::cout << "已更新: " << id << "\n";
  }
  return 0;
}

// ---------- branch（有 rev） ----------
int update_branch(const std::vector<std::string>& args,
                  const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "branch", true, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"name", "founder_person_id", "parent_branch_id",
                             "generation_char", "note", "rev"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  BranchService svc(*db);
  auto got = svc.get_branch(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Branch v = *got;
  if (!take_required_string(patch, "name", v.name, why)) return fail(why);
  if (!take_optional(patch, "founder_person_id", v.founder_person_id, why)) return fail(why);
  if (!take_optional(patch, "parent_branch_id", v.parent_branch_id, why)) return fail(why);
  if (!take_optional(patch, "generation_char", v.generation_char, why)) return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  v.rev = rev;
  return emit_update(svc.update_branch(v), format, id);
}

// ---------- place（无 rev） ----------
int update_place(const std::vector<std::string>& args,
                 const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "place", false, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"name", "type", "modern_admin", "historical_name",
                             "lat", "lng", "note"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  PlaceService svc(*db);
  auto got = svc.get_place(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Place v = *got;
  if (!take_required_string(patch, "name", v.name, why)) return fail(why);
  if (!take_optional_enum(patch, "type", v.type, place_type_from_string, why)) return fail(why);
  if (!take_optional(patch, "modern_admin", v.modern_admin, why)) return fail(why);
  if (!take_optional(patch, "historical_name", v.historical_name, why)) return fail(why);
  if (!take_optional(patch, "lat", v.lat, why)) return fail(why);
  if (!take_optional(patch, "lng", v.lng, why)) return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  return emit_update(svc.update_place(v), format, id);
}

// ---------- union（有 rev；members 整体替换需专门语义，暂不纳入补丁） ----------
int update_union(const std::vector<std::string>& args,
                 const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "union", true, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"type", "status", "sequence", "start_date",
                             "end_date", "place_id", "note", "rev"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  UnionService svc(*db);
  auto got = svc.get_union(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Union v = *got;
  if (!take_enum(patch, "type", v.type, union_type_from_string, why)) return fail(why);
  if (!take_enum(patch, "status", v.status, union_status_from_string, why)) return fail(why);
  if (!take_optional(patch, "sequence", v.sequence, why)) return fail(why);
  if (!take_date(patch, "start_date", v.start_date, why)) return fail(why);
  if (!take_date(patch, "end_date", v.end_date, why)) return fail(why);
  if (!take_optional(patch, "place_id", v.place_id, why)) return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  v.rev = rev;
  return emit_update(svc.update_union(v), format, id);
}

// ---------- migration（无 rev） ----------
int update_migration(const std::vector<std::string>& args,
                     const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "migration", false, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"subject_type", "subject_id", "from_place_id",
                             "to_place_id", "date", "reason", "route", "note"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  MigrationService svc(*db);
  auto got = svc.get_migration(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Migration v = *got;
  if (!take_enum(patch, "subject_type", v.subject_type,
                 migration_subject_from_string, why))
    return fail(why);
  if (!take_required_string(patch, "subject_id", v.subject_id, why)) return fail(why);
  if (!take_optional(patch, "from_place_id", v.from_place_id, why)) return fail(why);
  if (!take_optional(patch, "to_place_id", v.to_place_id, why)) return fail(why);
  if (!take_date(patch, "date", v.date, why)) return fail(why);
  if (!take_optional(patch, "reason", v.reason, why)) return fail(why);
  if (!take_optional(patch, "route", v.route, why)) return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  return emit_update(svc.update_migration(v), format, id);
}

// ---------- source（无 rev） ----------
int update_source(const std::vector<std::string>& args,
                  const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "source", false, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"type", "title", "author", "year_text",
                             "repository", "uri", "citation_text", "note"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  SourceService svc(*db);
  auto got = svc.get_source(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Source v = *got;
  if (!take_enum(patch, "type", v.type, source_type_from_string, why)) return fail(why);
  if (!take_required_string(patch, "title", v.title, why)) return fail(why);
  if (!take_optional(patch, "author", v.author, why)) return fail(why);
  if (!take_optional(patch, "year_text", v.year_text, why)) return fail(why);
  if (!take_optional(patch, "repository", v.repository, why)) return fail(why);
  if (!take_optional(patch, "uri", v.uri, why)) return fail(why);
  if (!take_optional(patch, "citation_text", v.citation_text, why)) return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  return emit_update(svc.update_source(v), format, id);
}

// ---------- citation（无 rev） ----------
int update_citation(const std::vector<std::string>& args,
                    const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "citation", false, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"subject_type", "subject_id", "source_id",
                             "locator", "confidence", "note"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  CitationService svc(*db);
  auto got = svc.get_citation(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Citation v = *got;
  if (!take_enum(patch, "subject_type", v.subject_type,
                 citation_subject_from_string, why))
    return fail(why);
  if (!take_required_string(patch, "subject_id", v.subject_id, why)) return fail(why);
  if (!take_required_string(patch, "source_id", v.source_id, why)) return fail(why);
  if (!take_optional(patch, "locator", v.locator, why)) return fail(why);
  if (!take_enum(patch, "confidence", v.confidence, confidence_from_string, why))
    return fail(why);
  if (!take_optional(patch, "note", v.note, why)) return fail(why);
  return emit_update(svc.update_citation(v), format, id);
}

// ---------- document（无 rev） ----------
int update_document(const std::vector<std::string>& args,
                    const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  int rc = 0;
  if (!parse_patch_args(args, "document", false, id, patch, rev, rc)) return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"type", "title", "author", "date_text",
                             "edition", "content", "seq"},
                            why) ||
      !reject_locked_fields(patch, {"id"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  DocumentService svc(*db);
  auto got = svc.get_document(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Document v = *got;
  if (!take_enum(patch, "type", v.type, document_type_from_string, why)) return fail(why);
  if (!take_required_string(patch, "title", v.title, why)) return fail(why);
  if (!take_optional(patch, "author", v.author, why)) return fail(why);
  if (!take_optional(patch, "date_text", v.date_text, why)) return fail(why);
  if (!take_optional(patch, "edition", v.edition, why)) return fail(why);
  if (!take_optional(patch, "content", v.content, why)) return fail(why);
  if (!take_optional(patch, "seq", v.seq, why)) return fail(why);
  return emit_update(svc.update_document(v), format, id);
}

// ---------- event（带 rev 乐观锁；created_at 锁定；写修订记录） ----------
int update_event(const std::vector<std::string>& args,
                 const std::string& db_path, const std::string& format) {
  std::string id;
  nlohmann::json patch;
  std::int64_t rev = -1;
  std::string actor;
  std::string reason;
  int rc = 0;
  if (!parse_patch_args(args, "event", true, id, patch, rev, rc, &actor,
                        &reason))
    return rc;
  std::string why;
  if (!check_allowed_fields(patch,
                            {"subject_type", "subject_id", "type", "date",
                             "place_id", "description", "rev"},
                            why) ||
      !reject_locked_fields(patch, {"id", "created_at"}, why))
    return fail(why);

  auto db = open_db(db_path);
  if (!db) {
    print_error(db.error());
    return exit_code_for(db.error());
  }
  EventService svc(*db);
  auto got = svc.get_event(id);
  if (!got) {
    print_error(got.error());
    return exit_code_for(got.error());
  }
  Event v = *got;
  if (!take_enum(patch, "subject_type", v.subject_type,
                 event_subject_from_string, why))
    return fail(why);
  if (!take_required_string(patch, "subject_id", v.subject_id, why)) return fail(why);
  if (!take_enum(patch, "type", v.type, event_type_from_string, why)) return fail(why);
  if (!take_date(patch, "date", v.date, why)) return fail(why);
  if (!take_optional(patch, "place_id", v.place_id, why)) return fail(why);
  if (!take_optional(patch, "description", v.description, why)) return fail(why);
  v.rev = static_cast<int>(rev);
  EventChangeContext ctx{actor, reason};
  return emit_update(svc.update_event(v, ctx), format, id);
}

}  // namespace

int cmd_entity_update(const std::string& group,
                      const std::vector<std::string>& args,
                      const std::string& db_path,
                      const std::string& format) {
  if (group == "branch") return update_branch(args, db_path, format);
  if (group == "place") return update_place(args, db_path, format);
  if (group == "union") return update_union(args, db_path, format);
  if (group == "migration") return update_migration(args, db_path, format);
  if (group == "source") return update_source(args, db_path, format);
  if (group == "citation") return update_citation(args, db_path, format);
  if (group == "document") return update_document(args, db_path, format);
  if (group == "event") return update_event(args, db_path, format);
  return fail("不支持补丁更新的命令组: " + group);
}

}  // namespace genea_cli
