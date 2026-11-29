// 世系树面板的渲染层（ImGui）。重建决策与后台装载/采纳在
// tree_panel_state.cpp——无 imgui 依赖、可被 gui-tests 无头驱动；
// 本 TU 只把状态机的 API 画出来，不含任何装配逻辑。

#include <genealogy/gui/panels/tree_panel.hpp>

#include <imgui.h>

#include <string>
#include <algorithm>
#include <vector>

#include <genealogy/lineage/graph.hpp>
#include <genealogy/lineage/tree.hpp>

namespace genealogy::gui {

bool TreePanel::move_focus(int direction, const std::string& current) {
  // 方向键导航（第五批查阅流）：全部走 PersonGraph 邻接。语义：
  // 0=父（↑） 1=长子（↓） 2=前一个兄弟（←） 3=后一个兄弟（→）。
  if (graph_ == nullptr) return false;
  const Person* target = nullptr;
  if (direction == 0) {
    target = graph_->father_of(current);
    if (target == nullptr) target = graph_->mother_of(current);
  } else if (direction == 1) {
    const auto& kids = graph_->children_of(current);
    if (!kids.empty()) target = kids.front();
  } else {
    // 兄弟：同父（无父则同母）子女列表含自身，按邻接序取前/后
    // （children_of 排序 = 行几 → 出生日期 → id，与树展示一致）
    const Person* father = graph_->father_of(current);
    std::vector<const Person*> sibs;
    if (father != nullptr) sibs = graph_->children_of(father->id);
    if (sibs.empty()) {
      const Person* mother = graph_->mother_of(current);
      if (mother != nullptr) sibs = graph_->children_of(mother->id);
    }
    for (std::size_t i = 0; i < sibs.size(); ++i) {
      if (sibs[i]->id != current) continue;
      if (direction == 2 && i > 0) target = sibs[i - 1];
      if (direction == 3 && i + 1 < sibs.size()) target = sibs[i + 1];
      break;
    }
  }
  if (target == nullptr) return false;
  state_.selected_person_id = target->id;
  return true;
}

void TreePanel::draw_node(const lineage::TreeNode& node,
                          const std::string& root_id) {
  if (node.person == nullptr) {
    ImGui::BulletText("（空节点）");
    return;
  }
  const Person& p = *node.person;
  const std::string label = p.family_name + p.given_name +
                            (p.generation_no
                                 ? "（" + std::to_string(*p.generation_no) + "世）"
                                 : std::string{});
  const bool is_root = p.id == root_id;
  const bool leaf = node.children.empty();

  ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen |
                             ImGuiTreeNodeFlags_OpenOnArrow |
                             ImGuiTreeNodeFlags_SpanFullWidth;
  if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;
  if (is_root) flags |= ImGuiTreeNodeFlags_Selected;

  ImGui::PushID(p.id.c_str());
  const bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
  ImGui::SameLine();
  if (ImGui::SmallButton("选")) {
    state_.selected_person_id = p.id;
  }
  if (open) {
    for (const auto& c : node.children) {
      draw_node(c, root_id);
    }
    ImGui::TreePop();
  }
  ImGui::PopID();
}

void TreePanel::draw(DbSession& session) {
  if (!session.is_open()) {
    ImGui::TextDisabled("（未打开数据库）");
    return;
  }

  const std::string root = state_.selected_person_id;
  ImGui::SetNextItemWidth(80);
  ImGui::InputInt("展开代数", &depth_);
  if (depth_ < 1) depth_ = 1;
  if (depth_ > 30) depth_ = 30;
  ImGui::SameLine();
  ImGui::TextDisabled("（根: %s）", root.empty() ? "未选中" : root.c_str());
  ImGui::SameLine();
  if (ImGui::SmallButton("缩小")) set_zoom(zoom() - 0.1F);
  ImGui::SameLine();
  ImGui::Text("%.0f%%", zoom() * 100.0F);
  ImGui::SameLine();
  if (ImGui::SmallButton("放大")) set_zoom(zoom() + 0.1F);
  ImGui::SameLine();
  if (ImGui::SmallButton("复位视图")) reset_view();
  ImGui::SameLine();
  ImGui::TextDisabled("Ctrl+滚轮缩放 · 中键拖拽平移 · ↑↓←→ 切焦点");

  ImGui::Separator();

  if (root.empty()) {
    ImGui::TextDisabled("在别处选中一个人物，这里展开其子孙树。");
    return;
  }

  // 采纳后台结果 + 按需重建：决策与线程管理在状态机
  // （tree_panel_state.cpp，可无头单测），这里只画。
  poll();
  if (needs_rebuild(root, depth_) && !load_in_flight()) {
    begin_load(session, root, depth_);
  }

  if (load_in_flight()) {
    ImGui::TextDisabled("装载中…（20 万级装载在后台线程跑，UI 不冻结）");
    return;
  }
  if (!error_.empty()) {
    ImGui::TextColored(ImVec4(1.0F, 0.4F, 0.4F, 1.0F), "%s", error_.c_str());
    return;
  }
  if (!has_tree_ || !tree_) {
    return;
  }

  // 方向键焦点移动：每帧只判一次（此前写在 draw_node 递归里，
  // 每个可见节点都响应同一次按键，按一下会跳十几级）。
  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
    const std::string cur = state_.selected_person_id;
    if (!cur.empty()) {
      if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move_focus(0, cur);
      else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move_focus(1, cur);
      else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) move_focus(2, cur);
      else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) move_focus(3, cur);
    }
  }

  ImGui::BeginChild("tree_scroll", ImVec2(0, 0), ImGuiChildFlags_None,
                    ImGuiWindowFlags_HorizontalScrollbar);
  // Ctrl+滚轮缩放（不截获普通滚轮，保留滚动树的能力）
  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl && io.MouseWheel != 0.0F &&
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
    set_zoom(zoom() + io.MouseWheel * 0.1F);
  }
  // 中键拖拽平移：按下点记录锚点与当时滚动量，移动时换算为滚动增量
  if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) &&
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
    if (!panning_) {
      panning_ = true;
      pan_anchor_x_ = io.MousePos.x;
      pan_anchor_y_ = io.MousePos.y;
      pan_scroll_x_ = scroll_x_;
      pan_scroll_y_ = scroll_y_;
    }
    const float dx = io.MousePos.x - pan_anchor_x_;
    const float dy = io.MousePos.y - pan_anchor_y_;
    scroll_x_ = std::max(0.0F, pan_scroll_x_ - dx);
    scroll_y_ = std::max(0.0F, pan_scroll_y_ - dy);
  } else {
    panning_ = false;
  }
  ImGui::SetScrollX(scroll_x_);
  ImGui::SetScrollY(scroll_y_);
  ImGui::SetWindowFontScale(zoom_);
  draw_node(*tree_, root);
  ImGui::EndChild();
  // EndChild 后当前窗口切回父面板——复位缩放，避免污染工具栏文字
  ImGui::SetWindowFontScale(1.0F);
}

}  // namespace genealogy::gui