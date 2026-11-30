#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace genealogy {

// 事件修订记录：保存变更前后的完整事件快照。
// actor 是调用方自报标签，无鉴权语义，仅作线索；不可作为「谁改的」证据。
enum class EventRevisionOp { Baseline, Update, Delete, Restore };

std::string to_string(EventRevisionOp op);
std::optional<EventRevisionOp> event_revision_op_from_string(
    const std::string& s);

struct EventRevision {
  std::string id;
  std::string event_id;
  int rev = 0;
  EventRevisionOp op = EventRevisionOp::Update;
  std::string before_json;
  std::string after_json;
  std::optional<std::string> actor;
  std::optional<std::string> reason;
  std::string changed_at;
};

nlohmann::json to_json(const EventRevision& v);

}  // namespace genealogy
