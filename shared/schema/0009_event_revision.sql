-- 0009：事件乐观锁 + 修订历史（单谱单机）
--
-- 0001 的 audit_log 曾在 0007 以「联网时代服务端表」为由删除；本次按
-- agent 可写接口的实际需求重建**限定于 event** 的本地修订记录。与旧
-- audit_log 的区别：记录变更前后的完整快照，不依赖 actor 的可信度。
--
-- 注意：本迁移必须新文件。database.cpp 对已应用迁移做 SHA-256 校验，
-- 改动 0001-0008 会导致老库启动失败。

-- 乐观锁：存量事件统一从 rev=1 起算。
ALTER TABLE event ADD COLUMN rev INTEGER NOT NULL DEFAULT 1;

CREATE TABLE event_revision (
  id          TEXT PRIMARY KEY,
  event_id    TEXT NOT NULL,
  rev         INTEGER NOT NULL,
  op          TEXT NOT NULL CHECK (op IN
                ('baseline','update','delete','restore')),
  before_json TEXT NOT NULL,
  after_json  TEXT NOT NULL,
  actor       TEXT,
  reason      TEXT,
  changed_at  TEXT NOT NULL
);

-- 不建 REFERENCES event(id)：事件删除后审计记录必须保留。
CREATE INDEX idx_event_revision_event ON event_revision(event_id, rev);

-- 存量事件写入基线快照，使历史从升级点而非空表开始。
-- date 列存的是 GenealogyDate 的 JSON 文本；json_valid 防御老数据异常。
WITH snap AS (
  SELECT id, rev,
         json_object(
           'id', id,
           'subject_type', subject_type,
           'subject_id', subject_id,
           'type', type,
           'date', CASE WHEN date IS NOT NULL AND json_valid(date)
                        THEN json(date) ELSE NULL END,
           'place_id', place_id,
           'description', description,
           'created_at', created_at,
           'rev', rev
         ) AS j
  FROM event
)
INSERT INTO event_revision
  (id, event_id, rev, op, before_json, after_json, actor, reason, changed_at)
SELECT substr('7' || upper(hex(randomblob(16))), 1, 26), id, rev, 'baseline',
       j, j, 'system:baseline', '0009 迁移基线',
       strftime('%Y-%m-%dT%H:%M:%SZ','now')
FROM snap;
