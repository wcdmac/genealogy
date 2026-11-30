// 实体字段补丁更新统一入口（branch/place/union/migration/source/citation/document）。
// person 的 update 在 cmd_agent.cpp；book 已有专属 update；event 为追加型事实，
// 按领域设计不提供原地修改。
#pragma once

#include <string>
#include <vector>

namespace genea_cli {

// group 为命令组名（如 "branch"），args 不含命令组名与 "update" 子命令。
int cmd_entity_update(const std::string& group,
                      const std::vector<std::string>& args,
                      const std::string& db_path, const std::string& format);

}  // namespace genea_cli
