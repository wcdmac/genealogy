// 重复合并面板状态机（无 ImGui 依赖）。

#include <genealogy/gui/panels/merge_panel.hpp>

#include <genealogy/io/backup_service.hpp>
#include <genealogy/service/merge_service.hpp>

namespace genealogy::gui {

bool MergePanel::scan(DbSession& session, std::string* why) {
  genealogy::MergeService svc(session.db());
  auto pairs = svc.detect(200);
  if (!pairs) { *why = pairs.error().message(); return false; }
  pairs_ = *pairs;
  selected_ = pairs_.empty() ? -1 : 0;
  conflicts_.clear();
  return true;
}

bool MergePanel::preview(DbSession& session, const std::string& winner,
                         const std::string& loser, std::string* why) {
  genealogy::MergeService svc(session.db());
  auto found = svc.inspect(winner, loser);
  if (!found) { *why = found.error().message(); return false; }
  conflicts_ = *found;
  return true;
}

bool MergePanel::merge(DbSession& session, const std::string& backup_dir,
                       std::string* why) {
  if (selected_ < 0 || selected_ >= static_cast<int>(pairs_.size())) {
    *why = "请先选择一对重复人物";
    return false;
  }
  const auto& pair = pairs_[selected_];
  genealogy::MergeService svc(session.db());
  auto result = svc.merge(pair.winner_id, pair.loser_id, false, backup_dir);
  if (!result) { *why = result.error().message(); return false; }
  backup_path_ = result->backup_path;
  state_.selected_person_id = pair.winner_id;
  // 合并已成功落库；重扫失败只提示，不得报成"合并失败"
  std::string scan_why;
  if (!scan(session, &scan_why))
    state_.set_status("合并成功，但重扫重复列表失败: " + scan_why, true);
  return true;  // 合并后重新检测
}

bool MergePanel::undo_merge(DbSession& session, std::string* why) {
  if (backup_path_.empty()) {
    *why = "没有可撤销的合并记录";
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::exists(backup_path_, ec)) {
    *why = "合并前快照已不存在: " + backup_path_;
    return false;
  }
  const std::string path = session.path();
  // 与 BackupPanel::restore_and_reopen 同一序列：先停后台线程并清
  // 面板缓存，再关库释放 Windows 文件锁
  if (state_.before_db_close) state_.before_db_close();
  session.close();
  auto r = genealogy::io::restore_database(backup_path_, path, false);
  if (!r) {
    *why = r.error().message();
    std::string reopen_why;
    if (session.open(path, &reopen_why) && state_.after_db_open)
      state_.after_db_open(path);  // 失败也尽量恢复可用会话
    return false;
  }
  if (!session.open(path, why)) return false;
  state_.db_path = path;
  if (state_.after_db_open) state_.after_db_open(path);
  backup_path_.clear();  // 撤销完成，快照保留在磁盘供再撤销一次
  state_.set_status("合并已撤销，库已恢复到合并前快照");
  return true;
}

void MergePanel::clear() {
  pairs_.clear();
  conflicts_.clear();
  selected_ = -1;
  backup_path_.clear();
}

}  // namespace genealogy::gui
