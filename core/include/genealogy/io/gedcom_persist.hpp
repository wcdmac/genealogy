#pragma once

// GEDCOM 导入结果落库（第五批抽自 CLI：GUI 导入入口与 CLI 共用同一事务
// 语义，避免两份实现漂移）。

#include <genealogy/error.hpp>
#include <genealogy/io/gedcom.hpp>
#include <genealogy/repository/database.hpp>

namespace genealogy::io {

// 整份导入一个事务：服务层每条 INSERT 自成事务，WAL 下每次提交一次
// fsync（本机约 50 ms），1 万条要跑好几分钟。包进一个事务后是毫秒级，
// 且中途失败整批回滚不留半套谱。顺序：地点 → 人物（依赖序）→ 结合 →
// 事件 → 来源 → 引用（citation.source_id 外键先于引用）。
// 返回创建的记录总数。
Result<int> persist_import(Database& db, ImportResult& r);

}  // namespace genealogy::io
