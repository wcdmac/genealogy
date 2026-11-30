#pragma once

#include <string>
#include <vector>

#include <genealogy/error.hpp>
#include <genealogy/model/event.hpp>
#include <genealogy/model/event_revision.hpp>
#include <genealogy/repository/branch_repository.hpp>
#include <genealogy/repository/database.hpp>
#include <genealogy/repository/event_repository.hpp>
#include <genealogy/repository/event_revision_repository.hpp>
#include <genealogy/repository/person_repository.hpp>
#include <genealogy/repository/place_repository.hpp>
#include <genealogy/repository/union_repository.hpp>

namespace genealogy {

// 操作者标签：CLI 无鉴权，actor 只是调用方自报线索，不是身份证明。
struct EventChangeContext {
  std::string actor;
  std::string reason;
};

// 事件用例层。校验：主体必须存在（按 subject_type 分派到对应仓储）；
// 事件地点若填写必须存在。所有写操作在同一事务内记录修订历史。
class EventService {
 public:
  explicit EventService(Database& db);

  Result<Event> create_event(const Event& draft,
                             const EventChangeContext& ctx = {});
  Result<Event> update_event(const Event& event,
                             const EventChangeContext& ctx = {});
  Result<std::vector<Event>> list_events(const EventFilter& filter);
  Result<Event> get_event(const std::string& id);
  Result<void> remove_event(const std::string& id,
                            const EventChangeContext& ctx = {});
  Result<std::vector<EventRevision>> event_history(const std::string& event_id,
                                                    int limit = 50) const;
  // 恢复到第 target_rev 次修订之前的状态（撤销那次变更），
  // 并生成一条 op=restore 的新修订；原历史不删除。
  Result<Event> revert_event(const std::string& event_id, int target_rev,
                             const EventChangeContext& ctx = {});

 private:
  // 引用保护计数需要 CitationRepository（remove）
  Database* db_ = nullptr;
  Error validate(const Event& e);
  Result<EventRevision> record(const Event& before, const Event& after,
                               EventRevisionOp op,
                               const EventChangeContext& ctx);

  EventRepository repo_;
  EventRevisionRepository revisions_;
  PersonRepository persons_;
  UnionRepository unions_;
  BranchRepository branches_;
  PlaceRepository places_;
};

}  // namespace genealogy
