// genea agent 接口：字段补丁更新与 stdin 批处理。
// 目标：让 AI agent 以结构化方式读写领域数据，无需绕过 CLI 直写 SQLite
// （直写会跳过乐观锁、领域不变量与事务边界）。
#pragma once

#include <string>
#include <vector>

namespace genea_cli {

// genea person update <id> --json '<patch>' [--rev N]
// 补丁与 `genea person show --format json` 同构；rev 必填（乐观锁）。
int cmd_person_update(const std::vector<std::string>& args,
                      const std::string& db_path, const std::string& format);

// genea --input - [--stop-on-error]：从 stdin 或文件读 JSON 命令数组，
// 逐条执行并把每条的退出码与输出汇成结果数组；单条失败默认不中断批次。
int run_batch(const std::string& input_path, const std::string& db_path,
              const std::string& format, bool stop_on_error,
              const std::string& actor = {}, const std::string& reason = {});

}  // namespace genea_cli
