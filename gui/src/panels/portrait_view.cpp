// 人物卡照片显示（第五批）：头像附件 → OpenGL 纹理 → ImGui::Image。
// stb_image 公有领域单头解码（PNG/JPEG）；纹理按内容 sha 缓存——
// 内容寻址存储保证同 sha 同图，无需换库失效逻辑。
// GL 装载用 ImGui 自带的 imgui_impl_opengl3_loader.h（项目无 glad）。

#include <imgui_impl_opengl3_loader.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <genealogy/gui/db_session.hpp>
#include <genealogy/service/attachment_service.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

namespace genealogy::gui {

namespace {

struct PortraitTexture {
  unsigned int id = 0;
  int width = 0;
  int height = 0;
};

std::unordered_map<std::string, PortraitTexture> g_portrait_cache;
std::mutex g_portrait_mutex;

// 加载失败/文件缺失返回 id=0 的条目（负缓存：每帧不重试 IO，换人即换键）
PortraitTexture load_portrait(const std::string& sha,
                              const std::filesystem::path& path) {
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  const auto it = g_portrait_cache.find(sha);
  if (it != g_portrait_cache.end()) return it->second;

  PortraitTexture tex;
  stbi_set_flip_vertically_on_load(1);
  int channels = 0;
  stbi_uc* pixels = stbi_load(path.string().c_str(), &tex.width, &tex.height,
                              &channels, 4);
  if (pixels != nullptr) {
    glGenTextures(1, &tex.id);
    glBindTexture(GL_TEXTURE_2D, tex.id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex.width, tex.height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(pixels);
  }
  g_portrait_cache.emplace(sha, tex);
  return tex;
}

}  // namespace

// 供 app 关库时统一释放 GL 资源（跨库内容寻址缓存本可常驻，显式
// 释放让显存占用与会话同寿命）
void release_portrait_textures() {
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  for (auto& [sha, tex] : g_portrait_cache) {
    if (tex.id != 0) glDeleteTextures(1, &tex.id);
  }
  g_portrait_cache.clear();
}

void draw_portrait(DbSession& session,
                   const std::optional<std::string>& attachment_id,
                   float max_size) {
  if (!attachment_id || attachment_id->empty()) return;
  AttachmentService att(session.db());
  auto a = att.get(*attachment_id);
  if (!a) return;
  const auto path = att.content_path_of(*a);
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    ImGui::TextDisabled("（照片文件缺失: %s）", a->filename.c_str());
    return;
  }
  const PortraitTexture tex = load_portrait(a->sha256, path);
  if (tex.id == 0) {
    ImGui::TextDisabled("（照片解码失败: %s）", a->filename.c_str());
    return;
  }
  const float scale =
      max_size / static_cast<float>((std::max)(tex.width, tex.height));
  // ImTextureID = ImU64（1.92 起），直接整型装填
  ImGui::Image(static_cast<ImTextureID>(tex.id),
               ImVec2(tex.width * scale, tex.height * scale));
  if (ImGui::IsItemHovered() && a->caption && !a->caption->empty()) {
    ImGui::SetTooltip("%s", a->caption->c_str());
  }
}

}  // namespace genealogy::gui
