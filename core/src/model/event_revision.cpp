#include <genealogy/model/event_revision.hpp>

#include <nlohmann/json.hpp>

namespace genealogy {

std::string to_string(EventRevisionOp op) {
  switch (op) {
    case EventRevisionOp::Baseline: return "baseline";
    case EventRevisionOp::Update: return "update";
    case EventRevisionOp::Delete: return "delete";
    case EventRevisionOp::Restore: return "restore";
  }
  return "update";
}

std::optional<EventRevisionOp> event_revision_op_from_string(
    const std::string& s) {
  if (s == "baseline") return EventRevisionOp::Baseline;
  if (s == "update") return EventRevisionOp::Update;
  if (s == "delete") return EventRevisionOp::Delete;
  if (s == "restore") return EventRevisionOp::Restore;
  return std::nullopt;
}

nlohmann::json to_json(const EventRevision& v) {
  nlohmann::ordered_json j;
  j["id"] = v.id;
  j["event_id"] = v.event_id;
  j["rev"] = v.rev;
  j["op"] = to_string(v.op);
  auto before = nlohmann::json::parse(v.before_json, nullptr, false);
  auto after = nlohmann::json::parse(v.after_json, nullptr, false);
  j["before"] = before.is_discarded() ? nlohmann::json::object() : before;
  j["after"] = after.is_discarded() ? nlohmann::json::object() : after;
  if (v.actor) j["actor"] = *v.actor;
  if (v.reason) j["reason"] = *v.reason;
  j["changed_at"] = v.changed_at;
  return j;
}

}  // namespace genealogy
