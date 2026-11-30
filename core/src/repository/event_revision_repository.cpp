#include <genealogy/repository/event_revision_repository.hpp>

#include <sqlite3.h>

#include <string>
#include <vector>

#include <genealogy/ulid.hpp>

#include "sqlite_util.hpp"

namespace genealogy {
namespace {

using repo_internal::Stmt;
using repo_internal::col_opt_text;
using repo_internal::col_text;

constexpr const char* kCols =
    "id, event_id, rev, op, before_json, after_json, actor, reason,"
    " changed_at";

EventRevision row_to_revision(sqlite3_stmt* st) {
  EventRevision r;
  r.id = col_text(st, 0);
  r.event_id = col_text(st, 1);
  r.rev = sqlite3_column_int(st, 2);
  r.op = event_revision_op_from_string(col_text(st, 3))
             .value_or(EventRevisionOp::Update);
  r.before_json = col_text(st, 4);
  r.after_json = col_text(st, 5);
  r.actor = col_opt_text(st, 6);
  r.reason = col_opt_text(st, 7);
  r.changed_at = col_text(st, 8);
  return r;
}

}  // namespace

EventRevisionRepository::EventRevisionRepository(Database& db) : db_(db) {}

Result<EventRevision> EventRevisionRepository::insert(
    const EventRevision& revision) {
  EventRevision r = revision;
  if (r.id.empty()) r.id = generate_ulid();
  Stmt st(db_.raw(),
          "INSERT INTO event_revision"
          "(id, event_id, rev, op, before_json, after_json, actor, reason,"
          " changed_at) VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9)");
  if (!st.ok()) {
    return Error{ErrorCode::Internal,
                 std::string("准备修订记录插入失败: ") +
                     sqlite3_errmsg(db_.raw())};
  }
  sqlite3_bind_text(st.get(), 1, r.id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st.get(), 2, r.event_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(st.get(), 3, r.rev);
  sqlite3_bind_text(st.get(), 4, to_string(r.op).c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st.get(), 5, r.before_json.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st.get(), 6, r.after_json.c_str(), -1, SQLITE_TRANSIENT);
  repo_internal::bind_opt_text(st.get(), 7, r.actor);
  repo_internal::bind_opt_text(st.get(), 8, r.reason);
  sqlite3_bind_text(st.get(), 9, r.changed_at.c_str(), -1, SQLITE_TRANSIENT);
  if (sqlite3_step(st.get()) != SQLITE_DONE) {
    return Error{ErrorCode::Internal,
                 std::string("修订记录插入失败: ") + sqlite3_errmsg(db_.raw())};
  }
  return r;
}

Result<std::vector<EventRevision>> EventRevisionRepository::list(
    const std::string& event_id, int limit) const {
  const std::string sql = std::string("SELECT ").append(kCols) +
                          " FROM event_revision WHERE event_id=?1"
                          " ORDER BY rev DESC, rowid DESC LIMIT ?2";
  Stmt st(db_.raw(), sql.c_str());
  if (!st.ok()) {
    return Error{ErrorCode::Internal,
                 std::string("准备修订记录查询失败: ") +
                     sqlite3_errmsg(db_.raw())};
  }
  sqlite3_bind_text(st.get(), 1, event_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(st.get(), 2, limit > 0 ? limit : 50);
  std::vector<EventRevision> out;
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
    out.push_back(row_to_revision(st.get()));
  }
  if (rc != SQLITE_DONE) {
    return Error{ErrorCode::Internal,
                 std::string("修订记录查询失败: ") + sqlite3_errmsg(db_.raw())};
  }
  return out;
}

Result<EventRevision> EventRevisionRepository::get_by_rev(
    const std::string& event_id, int rev) const {
  const std::string sql = std::string("SELECT ").append(kCols) +
                          " FROM event_revision WHERE event_id=?1 AND rev=?2"
                          " ORDER BY rowid DESC LIMIT 1";
  Stmt st(db_.raw(), sql.c_str());
  if (!st.ok()) {
    return Error{ErrorCode::Internal,
                 std::string("准备修订记录查询失败: ") +
                     sqlite3_errmsg(db_.raw())};
  }
  sqlite3_bind_text(st.get(), 1, event_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(st.get(), 2, rev);
  const int rc = sqlite3_step(st.get());
  if (rc == SQLITE_ROW) return row_to_revision(st.get());
  if (rc != SQLITE_DONE) {
    return Error{ErrorCode::Internal,
                 std::string("修订记录查询失败: ") + sqlite3_errmsg(db_.raw())};
  }
  return not_found("修订版本不存在: " + event_id + "@" +
                   std::to_string(rev));
}

}  // namespace genealogy
