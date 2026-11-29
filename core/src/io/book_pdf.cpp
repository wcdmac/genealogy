#include <genealogy/io/book_pdf.hpp>

#include <genealogy/io/layout_data.hpp>
#include <genealogy/io/layout_geometry.hpp>
#include <genealogy/util/utf8.hpp>

#include <hpdf.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace genealogy::io {

namespace {

// 页面物理尺寸：SVG 版面 720×1040 px 以 0.75 缩放 → 540×780 pt
// （约等于 16 开谱册比例；像素→点 uniform 缩放，装饰与文字同比例）。
constexpr double kScale = 0.75;

struct PageStyle {
  bool show_banxin = false;
  bool show_yuwei = false;
  bool show_xiangbi = false;
  bool show_shuer = false;
  bool show_frame = false;
  bool show_grid = false;
  std::string frame_outer_rules = "none";
  std::string side_top = "none", side_bottom = "none",
              side_left = "none", side_right = "none";
  int binding_holes = 0;
  double binding_ratio = 0.25;
  std::string binding_thread = "#444";
  std::string yuwei_style = "single_black";
  int yuwei_count = 1;
  double yuwei_upper = 0.08, yuwei_lower = 0.92;
  int xiangbi_lines = 0;
  int col_count = 10;
};

PageStyle parse_style(const nlohmann::json& j) {
  PageStyle st;
  auto enabled = [&](const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_object() && it->value("enabled", false);
  };
  auto text_of = [&](const nlohmann::json& o, const char* key,
                     const std::string& fb) -> std::string {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : fb;
  };
  st.show_banxin = enabled("banxin");
  st.show_yuwei = enabled("yuwei");
  st.show_xiangbi = enabled("xiangbi");
  st.show_shuer = enabled("shuer");
  st.show_frame = enabled("frame");
  if (st.show_frame) {
    const auto& fj = j["frame"];
    st.frame_outer_rules = text_of(fj, "outer_rules", "double");
    const auto side_it = fj.find("side_rules");
    if (side_it != fj.end() && side_it->is_object()) {
      st.side_top = text_of(*side_it, "top", st.frame_outer_rules);
      st.side_bottom = text_of(*side_it, "bottom", st.frame_outer_rules);
      st.side_left = text_of(*side_it, "left", st.frame_outer_rules);
      st.side_right = text_of(*side_it, "right", st.frame_outer_rules);
    } else {
      st.side_top = st.side_bottom = st.side_left = st.side_right =
          st.frame_outer_rules;
    }
  }
  if (const auto it = j.find("binding"); it != j.end() && it->is_object()) {
    st.binding_holes = it->value("holes", 4);
    st.binding_ratio = it->value("spacing_ratio", 0.25);
    st.binding_thread = text_of(*it, "thread_color", "#444");
  }
  if (const auto it = j.find("yuwei"); it != j.end() && it->is_object()) {
    st.yuwei_style = text_of(*it, "style", "single_black");
    st.yuwei_count = std::max(1, it->value("count", 1));
    st.yuwei_upper = it->value("upper_y_ratio", 0.08);
    st.yuwei_lower = it->value("lower_y_ratio", 0.92);
  }
  if (const auto it = j.find("xiangbi"); it != j.end() && it->is_object()) {
    st.xiangbi_lines = std::max(1, it->value("line_count", 2));
  }
  if (const auto it = j.find("columns"); it != j.end() && it->is_object()) {
    st.show_grid = it->value("grid_rules", false);
    st.col_count = it->value("count", 10);
  }
  return st;
}

// #RRGGBB → RGB 三元组；非法输入回退黑色
void hex_rgb(const std::string& hex, float* rgb) {
  rgb[0] = rgb[1] = rgb[2] = 0.0F;
  if (hex.size() != 7 || hex[0] != '#') return;
  auto val = [&](const char* p) -> float {
    auto nib = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return 0;
    };
    return static_cast<float>((nib(p[0]) << 4) | nib(p[1])) / 255.0F;
  };
  rgb[0] = val(hex.c_str() + 1);
  rgb[1] = val(hex.c_str() + 3);
  rgb[2] = val(hex.c_str() + 5);
}

void set_stroke(HPDF_Page page, const std::string& hex, float width) {
  float rgb[3];
  hex_rgb(hex, rgb);
  HPDF_Page_SetRGBStroke(page, rgb[0], rgb[1], rgb[2]);
  HPDF_Page_SetLineWidth(page, static_cast<float>(width * kScale));
}

void set_fill(HPDF_Page page, const std::string& hex) {
  float rgb[3];
  hex_rgb(hex, rgb);
  HPDF_Page_SetRGBFill(page, rgb[0], rgb[1], rgb[2]);
}

void line(HPDF_Page page, double x1, double y1, double x2, double y2,
          double page_h) {
  HPDF_Page_MoveTo(page, static_cast<float>(x1 * kScale),
                   static_cast<float>(page_h - y1 * kScale));
  HPDF_Page_LineTo(page, static_cast<float>(x2 * kScale),
                   static_cast<float>(page_h - y2 * kScale));
  HPDF_Page_Stroke(page);
}

void rect(HPDF_Page page, double x, double y, double w, double h,
          double page_h, bool stroke_only = true) {
  // SVG rect 的 y 是上边；PDF 矩形用左下角
  HPDF_Page_Rectangle(page, static_cast<float>(x * kScale),
                      static_cast<float>(page_h - (y + h) * kScale),
                      static_cast<float>(w * kScale),
                      static_cast<float>(h * kScale));
  if (stroke_only) {
    HPDF_Page_Stroke(page);
  } else {
    HPDF_Page_Fill(page);
  }
}

// 错误回调：只记录，统一在保存后检查
void error_callback(HPDF_STATUS error_no, HPDF_STATUS detail_no,
                    void* /*user_data*/) {
  std::fprintf(stderr, "[libharu] error 0x%04x detail %u\n",
               static_cast<unsigned>(error_no),
               static_cast<unsigned>(detail_no));
}

}  // namespace

Result<void> export_book_pdf(const std::vector<LayoutOptions>& pages,
                             const std::string& font_path,
                             const std::string& out_path) {
  if (pages.empty()) {
    return invalid_argument("没有可导出的版式页");
  }
  HPDF_Doc doc = HPDF_New(error_callback, nullptr);
  if (doc == nullptr) {
    return internal("libharu 文档对象创建失败");
  }

  HPDF_UseUTFEncodings(doc);
  HPDF_SetCompressionMode(doc, HPDF_COMP_ALL);
  const char* font_name =
      HPDF_LoadTTFontFromFile(doc, font_path.c_str(), HPDF_TRUE);
  if (font_name == nullptr) {
    const HPDF_STATUS eno = HPDF_GetError(doc);
    HPDF_Free(doc);
    return Error{ErrorCode::IoError,
                 "PDF 字体加载失败（需 TrueType 形态）: " + font_path +
                     "（错误码 0x" + std::to_string(eno) +
                     "；可用「浏览器打印/另存 PDF」路径替代）"};
  }
  HPDF_Font font = HPDF_GetFont(doc, font_name, "UTF-8");
  if (font == nullptr) {
    HPDF_Free(doc);
    return Error{ErrorCode::IoError, "PDF 字体注册失败（UTF-8 编码）"};
  }

  // SVG 装饰要素色值 → RGB
  const std::string kInk = "#222222", kGrid = "#b9b0a0", kPaper = "#f7f1e3",
                    kBody = "#1a1a1a", kNote = "#444444",
                    kEm = "#a32d2d", kWarn = "#a32d2d";

  for (const auto& opt : pages) {
    auto pj = layout_preset_json(opt.preset);
    if (!pj) {
      HPDF_Free(doc);
      return pj.error();
    }
    const auto j = nlohmann::json::parse(*pj, nullptr, false);
    if (j.is_discarded()) {
      HPDF_Free(doc);
      return Error{ErrorCode::InvalidArgument,
                   "版式预设 JSON 解析失败: " + opt.preset};
    }
    const PageStyle st = parse_style(j);
    const LayoutGeometry geo =
        opt.geometry_override.value_or(LayoutGeometry::from_preset(j));
    const double page_h = geo.page_h;   // SVG 逻辑高（1040）
    const double pdf_h = page_h * kScale;
    const double pdf_w = geo.page_w * kScale;

    HPDF_Page page = HPDF_AddPage(doc);
    if (page == nullptr) {
      HPDF_Free(doc);
      return internal("PDF 页面创建失败");
    }
    HPDF_Page_SetWidth(page, static_cast<float>(pdf_w));
    HPDF_Page_SetHeight(page, static_cast<float>(pdf_h));

    const int frame_l = 90, frame_r = geo.page_w - 90;
    const int frame_t = 62, frame_b = geo.page_h - 62;
    const int center_w =
        j.value("banxin", nlohmann::json::object())
            .value("width", "24mm") == "18mm"
            ? 72
            : 96;
    const int center_x = (geo.page_w - center_w) / 2;

    // 纸底色
    set_fill(page, kPaper);
    HPDF_Page_Rectangle(page, 0, 0, static_cast<float>(pdf_w),
                        static_cast<float>(pdf_h));
    HPDF_Page_Fill(page);

    // ---- 栏线（外框/内框，四边独立） ----
    if (st.show_frame) {
      set_stroke(page, kInk, 1.4);
      const bool t = st.side_top != "none", b = st.side_bottom != "none";
      const bool l = st.side_left != "none", r = st.side_right != "none";
      if (t && b && l && r) {
        rect(page, frame_l, frame_t, frame_r - frame_l, frame_b - frame_t,
             page_h);
      } else {
        if (t) line(page, frame_l, frame_t, frame_r, frame_t, page_h);
        if (b) line(page, frame_l, frame_b, frame_r, frame_b, page_h);
        if (l) line(page, frame_l, frame_t, frame_l, frame_b, page_h);
        if (r) line(page, frame_r, frame_t, frame_r, frame_b, page_h);
      }
      if (st.frame_outer_rules == "double") {
        set_stroke(page, kInk, 0.6);
        rect(page, frame_l + 4, frame_t + 4, frame_r - frame_l - 8,
             frame_b - frame_t - 8, page_h);
      }
    }

    // ---- 装订线（虚线 + 孔） ----
    if (st.binding_holes > 0) {
      const int hole_x = frame_l - 28;
      set_stroke(page, st.binding_thread, 0.6);
      const HPDF_REAL dash[2] = {2, 3};
      HPDF_Page_SetDash(page, dash, 2, 0);
      line(page, hole_x, frame_t, hole_x, frame_b, page_h);
      HPDF_Page_SetDash(page, nullptr, 0, 0);
      float rgb[3];
      hex_rgb(st.binding_thread, rgb);
      for (int i = 0; i < st.binding_holes; ++i) {
        const int hy = static_cast<int>(
            frame_t + (frame_b - frame_t) *
                          (st.binding_ratio +
                           (1 - 2 * st.binding_ratio) * i /
                               std::max(1, st.binding_holes - 1)));
        set_fill(page, kPaper);
        HPDF_Page_SetRGBStroke(page, rgb[0], rgb[1], rgb[2]);
        HPDF_Page_SetLineWidth(page, static_cast<float>(0.8 * kScale));
        HPDF_Page_Circle(page, static_cast<float>(hole_x * kScale),
                          static_cast<float>(page_h - hy * kScale),
                          static_cast<float>(3 * kScale));
        HPDF_Page_FillStroke(page);
      }
    }

    // ---- 界行 ----
    if (st.show_grid) {
      set_stroke(page, kGrid, 0.5);
      const int usable_l = frame_l + 14, usable_r = center_x - 10;
      const int count = std::max(2, st.col_count / 2);
      for (int i = 0; i <= count; ++i) {
        const int x = usable_l + (usable_r - usable_l) * i / count;
        line(page, x, frame_t + 10, x, frame_b - 10, page_h);
      }
      for (int i = 0; i <= count; ++i) {
        const int x = center_x + center_w + 10 +
                      (frame_r - 14 - center_x - center_w - 10) * i / count;
        line(page, x, frame_t + 10, x, frame_b - 10, page_h);
      }
    }

    // ---- 版心：框 + 象鼻 + 鱼尾 + 书名/卷次/页码 ----
    if (st.show_banxin) {
      set_stroke(page, kInk, 0.8);
      rect(page, center_x, frame_t, center_w, frame_b - frame_t, page_h);
      if (st.show_xiangbi) {
        const int gap = st.xiangbi_lines > 1 ? 5 : 0;
        set_stroke(page, kInk, 0.8);
        for (int k = 0; k < st.xiangbi_lines; ++k) {
          const int off = k * gap;
          line(page, center_x, frame_t + 34 + off, center_x + center_w,
               frame_t + 34 + off, page_h);
          line(page, center_x, frame_b - 34 - off, center_x + center_w,
               frame_b - 34 - off, page_h);
        }
      }
      if (st.show_yuwei) {
        const int cx = center_x + center_w / 2;
        const int top_y = static_cast<int>(frame_t +
            (frame_b - frame_t) * st.yuwei_upper);
        const int bot_y = static_cast<int>(frame_t +
            (frame_b - frame_t) * st.yuwei_lower);
        // PDF 复刻：黑鱼尾画实心三角+横线；花/云/线鱼尾曲线退化直线
        auto draw_tail = [&](int yy, bool up) {
          set_stroke(page, kInk, 1.0);
          set_fill(page, kInk);
          const int dy = up ? 18 : -18;
          if (st.yuwei_style == "single_black" ||
              st.yuwei_style == "double_black") {
            HPDF_Page_MoveTo(page, static_cast<float>((cx - 26) * kScale),
                             static_cast<float>(page_h - yy * kScale));
            HPDF_Page_LineTo(page, static_cast<float>((cx + 26) * kScale),
                             static_cast<float>(page_h - yy * kScale));
            HPDF_Page_LineTo(page, static_cast<float>(cx * kScale),
                             static_cast<float>(page_h - (yy + dy) * kScale));
            HPDF_Page_ClosePath(page);
            HPDF_Page_Fill(page);
            HPDF_Page_SetLineWidth(page, static_cast<float>(1.0 * kScale));
            line(page, cx - 30, yy - 3, cx + 30, yy - 3, page_h);
          } else {
            // flower/cloud/line：直线近似（曲线鱼尾的 PDF 版退化表达）
            line(page, cx - 24, yy, cx + 24, yy, page_h);
            line(page, cx - 8, yy + (up ? 8 : -8), cx + 8, yy,
                 page_h);
          }
        };
        draw_tail(top_y, true);
        if (st.yuwei_count > 1) draw_tail(bot_y, false);
      }
      // 版心文字：横排居中（与 SVG 一致）
      const int cy = (frame_t + frame_b) / 2;
      HPDF_Page_BeginText(page);
      HPDF_Page_SetFontAndSize(page, font,
                               static_cast<float>(geo.note_px * kScale));
      set_fill(page, kBody);
      auto center_line = [&](int y_svg, const std::string& text) {
        if (text.empty()) return;
        HPDF_UINT len = 0;
        // TextRect 参数序：left, top, right, bottom（PDF 坐标，top 更大）
        HPDF_Page_TextRect(page,
                           static_cast<float>(center_x * kScale),
                           static_cast<float>(page_h - y_svg * kScale),
                           static_cast<float>((center_x + center_w) * kScale),
                           static_cast<float>(page_h - (y_svg + 14) * kScale),
                           text.c_str(), HPDF_TALIGN_CENTER, &len);
      };
      center_line(cy - 14, opt.volume_title);
      center_line(cy, opt.book_title.empty() ? "家谱" : opt.book_title);
      center_line(cy + 22, std::to_string(opt.page_number) + "/" +
                               std::to_string(opt.total_pages));
      HPDF_Page_EndText(page);
    }

    // ---- 书耳 ----
    if (st.show_shuer) {
      set_stroke(page, kInk, 0.8);
      rect(page, frame_l - 56, frame_t + 20, 52, 30, page_h);
      HPDF_Page_BeginText(page);
      HPDF_Page_SetFontAndSize(page, font,
                               static_cast<float>(geo.note_px * kScale));
      set_fill(page, kBody);
      const std::string ear = opt.volume_title.empty() ? "卷" : opt.volume_title;
      HPDF_UINT ear_len = 0;
      HPDF_Page_TextRect(page,
                         static_cast<float>((frame_l - 56) * kScale),
                         static_cast<float>(page_h - (frame_t + 20) * kScale),
                         static_cast<float>((frame_l - 4) * kScale),
                         static_cast<float>(page_h - (frame_t + 50) * kScale),
                         ear.c_str(), HPDF_TALIGN_CENTER, &ear_len);
      HPDF_Page_EndText(page);
    }

    // ---- 正文：与 SVG 渲染器同一 emit 循环，逐字符基线定位 ----
    // SVG 的竖排 <text> 由浏览器逐字下排；PDF 无原生竖排，按
    // row_y(start + k) 逐字给出同一位置（半行推进公式完全一致）。
    TextCursor cursor(geo);
    std::vector<TextCursor::Placement> em_marks;
    HPDF_Page_BeginText(page);
    for (const auto& n : opt.content) {
      auto emit = [&](const std::string_view cp, const char* style) {
        const bool note = std::strcmp(style, "note") == 0 ||
                          std::strcmp(style, "cont") == 0;
        TextCursor::Placement p;
        if (!cursor.place(note, p)) return;
        const int x = column_x(geo, p.col);
        if (x < geo.center_x + geo.center_w + 8) return;  // 与 SVG 同口跳过
        const int y_top = row_y(geo, p.half_row);
        const bool is_title = std::strcmp(style, "title") == 0;
        const bool is_note_s = note;
        const float size = static_cast<float>(
            (is_title ? geo.body_px * 1.27
                      : (is_note_s ? geo.note_px : geo.body_px)) *
            kScale);
        HPDF_Page_SetFontAndSize(page, font, size);
        set_fill(page, is_note_s && std::strcmp(style, "cont") == 0
                           ? kWarn
                           : (is_note_s ? kNote : kBody));
        // 基线 = 字符格顶 + 0.86 字高（CJK 字面在 em 框内的常规基线位）
        const double y_pdf = pdf_h - (y_top * kScale) - size * 0.86;
        HPDF_Page_TextOut(page, static_cast<float>(x * kScale),
                          static_cast<float>(y_pdf), cp.data());
        if (std::strcmp(style, "em") == 0) em_marks.push_back(p);
      };
      switch (n.kind) {
        case MarkupKind::Volume:
        case MarkupKind::Chapter:
        case MarkupKind::Section:
          for (const auto& cp : utf8_chars(n.text)) emit(cp, "title");
          break;
        case MarkupKind::Text:
          for (const auto& cp : utf8_chars(n.text)) emit(cp, "");
          break;
        case MarkupKind::Note:
        case MarkupKind::Marginal:
        case MarkupKind::Ear:
          for (const auto& cp : utf8_chars(n.text)) emit(cp, "note");
          break;
        case MarkupKind::Continuation:
          for (const auto& cp : utf8_chars(n.text)) emit(cp, "cont");
          break;
        case MarkupKind::Emphasis:
          for (const auto& cp : utf8_chars(n.text)) emit(cp, "em");
          break;
        case MarkupKind::Circle:
          emit("○", "dot");
          break;
        case MarkupKind::Dot:
          emit("、", "dot");
          break;
        case MarkupKind::Indent:
          for (int i = 0; i < n.value; ++i) emit("　", "");
          break;
        case MarkupKind::PageBreak:
          break;
      }
    }
    HPDF_Page_EndText(page);

    // ---- 专名线覆盖层（与 SVG 同公式） ----
    if (!em_marks.empty()) {
      set_stroke(page, kEm, 0.9);
      const int mark_dx = geo.mark_dx;
      const int over = std::max(2, static_cast<int>(std::lround(
                                       geo.body_px * 0.8)));
      const int under = std::max(2, static_cast<int>(std::lround(
                                       geo.body_px * 0.27)));
      std::size_t i = 0;
      while (i < em_marks.size()) {
        const int col = em_marks[i].col;
        std::size_t jj = i + 1;
        while (jj < em_marks.size() && em_marks[jj].col == col) ++jj;
        const int x = column_x(geo, col) + mark_dx;
        const int y1 = row_y(geo, em_marks[i].half_row) - over;
        const int y2 = row_y(geo, em_marks[jj - 1].half_row) + under;
        line(page, x, y1, x, y2, page_h);
        if (jj < em_marks.size() && em_marks[jj].col != col) {
          const int nx = column_x(geo, em_marks[jj].col) + mark_dx;
          const int ny = row_y(geo, em_marks[jj].half_row) - over;
          line(page, x, y2, nx, ny, page_h);
        }
        i = jj;
      }
    }
  }

  HPDF_SaveToFile(doc, out_path.c_str());
  const HPDF_STATUS err = HPDF_GetError(doc);
  HPDF_Free(doc);
  if (err != HPDF_NOERROR) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%04x", static_cast<unsigned>(err));
    return Error{ErrorCode::IoError, "PDF 写入失败（libharu 错误 " +
                                         std::string(buf) + "）: " + out_path};
  }
  return {};
}

}  // namespace genealogy::io
