#include <genealogy/repository/transaction.hpp>
#include <genealogy/service/event_service.hpp>

#include <genealogy/ulid.hpp>
#include <genealogy/model/citation.hpp>
#include <genealogy/repository/citation_repository.hpp>
#include <genealogy/util/time.hpp>

namespace genealogy {

EventService::EventService(Database& db)
    : db_(&db), repo_(db),
      revisions_(db),
      persons_(db),
      unions_(db),
      branches_(db),
      places_(db) {}

namespace {

std::optional<std::string> actor_of(const EventChangeContext& ctx) {
  return ctx.actor.empty() ? std::optional<std::string>("local")
                           : std::optional<std::string>(ctx.actor);
}

}  // namespace

Result<EventRevision> EventService::record(
    const Event& before, const Event& after, EventRevisionOp op,
    const EventChangeContext& ctx) {
  EventRevision r;
  r.event_id = after.id.empty() ? before.id : after.id;
  r.rev = after.rev;
  r.op = op;
  r.before_json = to_json(before).dump();
  r.after_json = to_json(after).dump();
  r.actor = actor_of(ctx);
  if (!ctx.reason.empty()) r.reason = ctx.reason;
  r.changed_at = utc_now_iso();
  return revisions_.insert(r);
}

Error EventService::validate(const Event& e) {
  if (e.subject_id.empty()) return invalid_argument("subject_id 必填");
  // 谱本体事件（Book 与历史 Lineage 兼容枚举）的 subject_id 必须是字面量
  // "book"——lineage 表已在 0007 删除，允许任意 ULID 会制造指向不存在
  // 实体的孤儿事件，重新破坏 0008 的修复。
  const bool book_subject = (e.subject_type == EventSubjectType::Book ||
                             e.subject_type == EventSubjectType::Lineage);
  if (book_subject) {
    if (e.subject_id != "book")
      return invalid_argument("谱本体事件的 subject_id 必须是 book");
  } else if (!is_valid_ulid(e.subject_id)) {
    return invalid_argument("subject_id 不是合法 ULID: " + e.subject_id);
  }

  // 主体存在性：按 subject_type 分派
  switch (e.subject_type) {
    case EventSubjectType::Person: {
      auto subject = persons_.get(e.subject_id);
      if (!subject) return not_found("事件主体（人物）不存在: " + e.subject_id);
      break;
    }
    case EventSubjectType::Union: {
      auto subject = unions_.get(e.subject_id);
      if (!subject) return not_found("事件主体（结合）不存在: " + e.subject_id);
      break;
    }
    case EventSubjectType::Branch: {
      auto subject = branches_.get(e.subject_id);
      if (!subject) return not_found("事件主体（支派）不存在: " + e.subject_id);
      break;
    }
    case EventSubjectType::Lineage:
    case EventSubjectType::Book: {
      // 单谱单库：谱本体事件无主体表可查（lineage 历史兼容 / book 即谱本体）
      break;
    }
  }

  if (e.place_id && !e.place_id->empty()) {
    auto place = places_.get(*e.place_id);
    if (!place) return not_found("事件地点不存在: " + *e.place_id);
  }
  return {};
}

Result<Event> EventService::create_event(const Event& draft,
                                         const EventChangeContext& ctx) {
  Event normalized = draft;
  normalized.rev = 1;
  if (normalized.place_id && normalized.place_id->empty())
    normalized.place_id.reset();
  if (auto err = validate(normalized); err) return err;

  Transaction tx(*db_);
  if (tx.error()) return tx.error().value();
  auto inserted = repo_.insert(normalized);
  if (!inserted) return inserted.error();
  // 新建事件也留一条基线，保证每个事件从创建起就有完整历史。
  auto baseline = record(*inserted, *inserted, EventRevisionOp::Baseline, ctx);
  if (!baseline) return baseline.error();
  if (auto c = tx.commit(); !c) return c.error();
  return inserted;
}

Result<Event> EventService::update_event(const Event& event,
                                         const EventChangeContext& ctx) {
  // 与 create 同口径：主体存在性、ULID 合法性与地点引用一并校验。
  // 乐观锁由仓储 WHERE rev=? 承担；修订记录与事件更新同一事务。
  if (event.id.empty()) return invalid_argument("id 必填");
  if (auto err = validate(event); err) return err;

  Transaction tx(*db_);
  if (tx.error()) return tx.error().value();
  auto before = repo_.get(event.id);
  if (!before) return before.error();
  auto updated = repo_.update(event);
  if (!updated) return updated.error();
  auto revision = record(*before, *updated, EventRevisionOp::Update, ctx);
  if (!revision) return revision.error();
  if (auto c = tx.commit(); !c) return c.error();
  return updated;
}

Result<std::vector<Event>> EventService::list_events(
    const EventFilter& filter) {
  return repo_.list(filter);
}

Result<Event> EventService::get_event(const std::string& id) {
  return repo_.get(id);
}

Result<void> EventService::remove_event(const std::string& id,
                                        const EventChangeContext& ctx) {
  // 预检与删除必须在同一写事务内，否则并发插入引用会留下孤儿（TOCTOU）。
  Transaction tx(*db_);
  if (tx.error()) return tx.error().value();
  // ROADMAP M7.2：删除被引事实时 409——事件被证据引用则拒绝，
  // 引用解除（删 citation）后即可删除。
  CitationRepository citations(*db_);
  auto cn = citations.count_for_subject(CitationSubjectType::Event, id);
  if (!cn) return cn.error();
  const int n = *cn;
  if (n > 0) {
    return conflict("事件被 " + std::to_string(n) +
                   " 条证据引用，先解除引用再删除");
  }
  auto before = repo_.get(id);
  if (!before) return before.error();

  EventRevision r;
  r.event_id = id;
  r.rev = before->rev;
  r.op = EventRevisionOp::Delete;
  r.before_json = to_json(*before).dump();
  r.after_json = "{}";  // 已删除：事件本身不存在，快照仅保留删除前状态
  r.actor = actor_of(ctx);
  if (!ctx.reason.empty()) r.reason = ctx.reason;
  r.changed_at = utc_now_iso();
  auto revision = revisions_.insert(r);
  if (!revision) return revision.error();

  auto removed = repo_.remove(id);
  if (!removed) return removed.error();
  if (auto c = tx.commit(); !c) return c.error();
  return {};
}

Result<std::vector<EventRevision>> EventService::event_history(
    const std::string& event_id, int limit) const {
  return revisions_.list(event_id, limit);
}

Result<Event> EventService::revert_event(const std::string& event_id,
                                         int target_rev,
                                         const EventChangeContext& ctx) {
  if (target_rev < 1) return invalid_argument("target_rev 必须大于 0");
  Transaction tx(*db_);
  if (tx.error()) return tx.error().value();
  auto current = repo_.get(event_id);
  if (!current) return current.error();
  auto target = revisions_.get_by_rev(event_id, target_rev);
  if (!target) return target.error();

  auto parsed = nlohmann::json::parse(target->before_json, nullptr, false);
  if (parsed.is_discarded()) return internal("修订快照损坏: " + target->id);
  auto restored = event_from_json(parsed);
  if (!restored) return restored.error();
  Event v = *restored;
  // id / created_at 是身份与创建事实，不随回退改写；rev 取当前值参与乐观锁。
  v.id = event_id;
  v.created_at = current->created_at;
  v.rev = current->rev;
  if (auto err = validate(v); err) return err;

  auto updated = repo_.update(v);
  if (!updated) return updated.error();
  EventChangeContext restore_ctx = ctx;
  if (restore_ctx.reason.empty())
    restore_ctx.reason = "回退至修订 " + std::to_string(target_rev) + " 之前";
  auto revision = record(*current, *updated, EventRevisionOp::Restore,
                         restore_ctx);
  if (!revision) return revision.error();
  if (auto c = tx.commit(); !c) return c.error();
  return updated;
}

}  // namespace genealogy
