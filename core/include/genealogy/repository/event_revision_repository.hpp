#pragma once

#include <string>
#include <vector>

#include <genealogy/error.hpp>
#include <genealogy/model/event_revision.hpp>
#include <genealogy/repository/database.hpp>

namespace genealogy {

// 事件修订记录仓储：只追加，不提供 update/remove。
// event_id 故意不加外键——事件删除后记录仍须保留。
class EventRevisionRepository {
 public:
  explicit EventRevisionRepository(Database& db);

  Result<EventRevision> insert(const EventRevision& revision);
  Result<std::vector<EventRevision>> list(const std::string& event_id,
                                          int limit = 50) const;
  Result<EventRevision> get_by_rev(const std::string& event_id, int rev) const;

 private:
  Database& db_;
};

}  // namespace genealogy
