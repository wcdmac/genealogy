// JSON 字段补丁的共用取值工具。
// 约定：字段缺省 = 不改；null = 清空 optional；类型不符 = 用法错误。
// 未知字段一律拒绝，避免 agent 拼错字段名却以为改成功了。
#pragma once

#include <nlohmann/json.hpp>

#include <genealogy/error.hpp>
#include <genealogy/model/genealogy_date.hpp>

#include <initializer_list>
#include <optional>
#include <string>
#include <type_traits>

namespace genea_cli {

inline bool check_allowed_fields(const nlohmann::json& patch,
                                 std::initializer_list<const char*> allowed,
                                 std::string& why) {
  for (auto it = patch.begin(); it != patch.end(); ++it) {
    bool known = false;
    for (const char* key : allowed) {
      if (it.key() == key) {
        known = true;
        break;
      }
    }
    if (!known) {
      why = "未知字段: " + it.key();
      return false;
    }
  }
  return true;
}

inline bool reject_locked_fields(const nlohmann::json& patch,
                                 std::initializer_list<const char*> locked,
                                 std::string& why) {
  for (const char* key : locked) {
    if (patch.contains(key)) {
      why = std::string("字段不可修改: ") + key;
      return false;
    }
  }
  return true;
}

template <typename T>
bool take_optional(const nlohmann::json& patch, const char* key,
                   std::optional<T>& dst, std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (it->is_null()) {
    dst.reset();
    return true;
  }
  if constexpr (std::is_same_v<T, std::string>) {
    if (!it->is_string()) {
      why = std::string(key) + " 必须是字符串或 null";
      return false;
    }
    dst = it->get<std::string>();
  } else if constexpr (std::is_integral_v<T>) {
    if (!it->is_number_integer()) {
      why = std::string(key) + " 必须是整数或 null";
      return false;
    }
    dst = it->get<T>();
  } else if constexpr (std::is_floating_point_v<T>) {
    if (!it->is_number()) {
      why = std::string(key) + " 必须是数值或 null";
      return false;
    }
    dst = it->get<T>();
  }
  return true;
}

inline bool take_required_string(const nlohmann::json& patch, const char* key,
                                 std::string& dst, std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (!it->is_string() || it->get<std::string>().empty()) {
    why = std::string(key) + " 必须是非空字符串";
    return false;
  }
  dst = it->get<std::string>();
  return true;
}

inline bool take_bool(const nlohmann::json& patch, const char* key, bool& dst,
                      std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (!it->is_boolean()) {
    why = std::string(key) + " 必须是布尔值";
    return false;
  }
  dst = it->get<bool>();
  return true;
}

// date 字段：null 清空 optional；值对象走 from_json（含格式与范围校验）。
inline bool take_date(const nlohmann::json& patch, const char* key,
                      std::optional<genealogy::GenealogyDate>& dst,
                      std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (it->is_null()) {
    dst.reset();
    return true;
  }
  auto d = genealogy::GenealogyDate::from_json(*it);
  if (!d) {
    why = d.error().message();
    return false;
  }
  dst = *d;
  return true;
}

inline bool take_date_value(const nlohmann::json& patch, const char* key,
                            genealogy::GenealogyDate& dst, std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (it->is_null()) {
    dst = genealogy::GenealogyDate{};
    return true;
  }
  auto d = genealogy::GenealogyDate::from_json(*it);
  if (!d) {
    why = d.error().message();
    return false;
  }
  dst = *d;
  return true;
}

// optional 枚举：null 清空；否则经 take_enum 校验后写入。
template <typename T, typename Fn>
bool take_optional_enum(const nlohmann::json& patch, const char* key,
                        std::optional<T>& dst, Fn fn, std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end()) return true;
  if (it->is_null()) {
    dst.reset();
    return true;
  }
  // 此处不调用下方的 take_enum：模板两阶段查找要求依赖名在定义处可见。
  const std::string text = it->get<std::string>();
  auto parsed = fn(text);
  if (!parsed) {
    why = std::string(key) + " 取值无效: " + text;
    return false;
  }
  dst = *parsed;
  return true;
}

// fn 返回 std::optional<T>；取值无效即报错，不静默回退默认值。
template <typename T, typename Fn>
bool take_enum(const nlohmann::json& patch, const char* key, T& dst, Fn fn,
               std::string& why) {
  const auto it = patch.find(key);
  if (it == patch.end() || it->is_null()) return true;
  if (!it->is_string()) {
    why = std::string(key) + " 必须是字符串";
    return false;
  }
  const std::string text = it->get<std::string>();
  auto v = fn(text);
  if (!v) {
    why = std::string(key) + " 取值无效: " + text;
    return false;
  }
  dst = *v;
  return true;
}

}  // namespace genea_cli
