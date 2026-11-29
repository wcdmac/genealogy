#include <genealogy/io/gedcom_persist.hpp>

#include <genealogy/repository/transaction.hpp>
#include <genealogy/service/citation_service.hpp>
#include <genealogy/service/event_service.hpp>
#include <genealogy/service/person_service.hpp>
#include <genealogy/service/place_service.hpp>
#include <genealogy/service/source_service.hpp>
#include <genealogy/service/union_service.hpp>

namespace genealogy::io {

Result<int> persist_import(Database& db, ImportResult& r) {
  Transaction tx(db);
  if (tx.error()) {
    return Error{ErrorCode::Internal,
                 "开启导入事务失败: " + tx.error()->message()};
  }

  PlaceService places(db);
  PersonService persons(db);
  UnionService unions(db);
  EventService events(db);
  SourceService sources(db);
  CitationService citations(db);
  int created = 0;

  for (const auto& pl : r.places) {
    auto made = places.create_place(pl);
    if (!made)
      return Error{made.error().code(), "建地点失败: " + made.error().message()};
    ++created;
  }
  for (const auto& p : order_by_dependency(r.persons)) {
    auto made = persons.create_person(p);
    if (!made)
      return Error{made.error().code(),
                   "建人物失败(" + p.family_name + p.given_name +
                       "): " + made.error().message()};
    ++created;
  }
  for (const auto& u : r.unions) {
    auto made = unions.create_union(u);
    if (!made)
      return Error{made.error().code(),
                   "建婚姻结合失败: " + made.error().message()};
    ++created;
  }
  for (const auto& e : r.events) {
    auto made = events.create_event(e);
    if (!made)
      return Error{made.error().code(),
                   "建事件失败: " + made.error().message()};
    ++created;
  }
  // 出处链（M7.5）：来源先于引用（citation.source_id 外键）
  for (const auto& s : r.sources) {
    auto made = sources.create_source(s);
    if (!made)
      return Error{made.error().code(),
                   "建来源失败: " + made.error().message()};
    ++created;
  }
  for (const auto& c : r.citations) {
    auto made = citations.create_citation(c);
    if (!made)
      return Error{made.error().code(),
                   "建证据引用失败: " + made.error().message()};
    ++created;
  }
  if (auto c = tx.commit(); !c) {
    return Error{c.error().code(),
                 "提交导入事务失败: " + c.error().message()};
  }
  return created;
}

}  // namespace genealogy::io
