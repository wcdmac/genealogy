// 排版导出面板的无 UI 状态机：组装输入、调 core 排版引擎、写文件。

#include <genealogy/gui/panels/export_panel.hpp>

#include <genealogy/gui/svg_preview.hpp>

#include <genealogy/io/book_html.hpp>
#include <genealogy/io/chart_svg.hpp>
#include <genealogy/io/layout_svg.hpp>
#include <genealogy/io/page_layout.hpp>
#include <genealogy/io/book_pdf.hpp>
#include <genealogy/lineage/graph.hpp>
#include <genealogy/repository/person_repository.hpp>
#include <genealogy/repository/union_repository.hpp>
#include <genealogy/service/book_service.hpp>
#include <genealogy/io/markup.hpp>
#include <genealogy/model/person.hpp>
#include <genealogy/repository/union_repository.hpp>

#include <fstream>

namespace genealogy::gui {

std::string ExportPanel::build_markup(DbSession& session,
                                       const std::string& focus_id) const {
  std::string out;
  if (focus_id.empty()) return out;
  auto focus = session.persons().get_person(focus_id);
  if (!focus) return out;

  out += "〔卷〕" + focus->family_name + "家谱\n";
  out += "〔章〕" + focus->family_name + focus->given_name + "世家\n";

  // 焦点本人 + 子女（有父子边的）作为正文，行传作夹注
  auto write_person = [&](const Person& p) {
    std::string line = p.family_name + p.given_name;
    if (p.courtesy_name && !p.courtesy_name->empty())
      line += "，字" + *p.courtesy_name;
    out += line + "。";
    if (p.biography && !p.biography->empty())
      out += "〔注〕" + *p.biography + "〔/注〕";
    out += "〔圈〕\n";
  };
  write_person(*focus);

  auto all = session.persons().list_persons(PersonFilter{});
  if (all) {
    for (const auto& p : *all) {
      if (p.father_id && *p.father_id == focus_id) write_person(p);
    }
  }
  return out;
}

bool ExportPanel::generate_layout(const std::string& markup,
                                  const std::string& preset,
                                  const std::string& body_size,
                                  const std::string& title,
                                  std::string* out_svg, std::string* why,
                                  int* page_count,
                                  std::vector<std::string>* all_pages) const {
  auto parsed = genealogy::io::parse_markup(markup);
  if (!parsed) {
    *why = parsed.error().message();
    return false;
  }
  genealogy::io::LayoutOptions opt;
  opt.preset = preset.empty() ? "guji_classic" : preset;
  opt.book_title = title.empty() ? "家谱" : title;
  opt.content = parsed->nodes;
  if (!body_size.empty()) {
    auto geo = genealogy::io::geometry_for_preset(opt.preset);
    if (geo) {
      auto pj = genealogy::io::layout_preset_json(opt.preset);
      if (pj) {
        auto j = nlohmann::json::parse(*pj, nullptr, false);
        if (!j.is_discarded()) {
          j["typography"]["body_size"] = body_size;
          opt.geometry_override = genealogy::io::LayoutGeometry::from_preset(j);
        }
      }
    }
  }
  // 先分页后渲染（第四轮 P2）：旧实现把全文塞进单页，emit_char 对放
  // 不下的字符静默丢弃——千字卷在 GUI 里无提示截断。与 CLI use-layout
  // 同构：分页点即真实换页点，预览显示第 1 页。
  genealogy::io::PageLayoutOptions pl;
  pl.source = opt.content;
  if (opt.geometry_override) {
    pl.geometry = *opt.geometry_override;
  } else {
    auto g = genealogy::io::geometry_for_preset(opt.preset);
    if (!g) {
      *why = g.error().message();
      return false;
    }
    pl.geometry = *g;
  }
  auto layout = genealogy::io::paginate_content(pl);
  if (!layout) {
    *why = layout.error().message();
    return false;
  }
  if (layout->pages.empty()) {
    *why = "没有可排版的内容";
    return false;
  }
  if (page_count) *page_count = static_cast<int>(layout->pages.size());
  opt.page_number = 1;
  opt.total_pages = layout->pages.size();
  opt.content = layout->pages[0].nodes;
  auto svg = genealogy::io::render_layout_page(opt);
  if (!svg) {
    *why = svg.error().message();
    return false;
  }
  *out_svg = *svg;
  if (all_pages) {
    for (const auto& pg : layout->pages) {
      io::LayoutOptions po = opt;
      po.content = pg.nodes;
      auto page_svg = genealogy::io::render_layout_page(po);
      if (!page_svg) {
        *why = page_svg.error().message();
        return false;
      }
      all_pages->push_back(std::move(*page_svg));
    }
  }
  return true;
}

bool ExportPanel::generate_chart(DbSession& session, const std::string& style,
                                 const std::string& focus_id, int depth,
                                 std::string* out_svg, std::string* why) const {
  PersonRepository people(session.db());
  PersonFilter pf;
  pf.limit = 200000;
  auto persons = people.list(pf);
  if (!persons) { *why = persons.error().message(); return false; }
  UnionRepository unions(session.db());
  UnionFilter uf;
  uf.limit = 200000;
  auto us = unions.list(uf);
  if (!us) { *why = us.error().message(); return false; }
  auto graph = lineage::PersonGraph::build(std::move(*persons), std::move(*us));
  io::ChartOptions opt;
  opt.graph = &graph;
  auto parsed = io::chart_style_from_string(style);
  if (parsed) opt.style_hint = *parsed;
  opt.focus_id = focus_id;
  opt.depth = depth;
  opt.title = "世系图";
  auto chart = io::render_chart_svg(opt);
  if (!chart) { *why = chart.error().message(); return false; }
  out_svg->clear();
  for (const auto& page : chart->pages) *out_svg += page.svg;
  return true;
}

bool ExportPanel::generate_book(DbSession& session, std::string* out_html,
                                std::string* why) const {
  genealogy::BookService books(session.db());
  auto book = books.get_book();
  if (!book) { *why = book.error().message(); return false; }
  PersonFilter pf;
  pf.limit = 200000;
  auto persons = session.persons().list_persons(pf);
  if (!persons) { *why = persons.error().message(); return false; }
  io::BookHtmlOptions opt;
  opt.book = &*book;
  opt.persons = &*persons;
  auto html = io::render_book_html(opt);
  if (!html) { *why = html.error().message(); return false; }
  *out_html = *html;
  return true;
}

bool ExportPanel::refresh_scene(std::string* why) {
  auto parsed = parse_own_svg(preview_);
  if (!parsed) {
    *why = parsed.error().message();
    return false;
  }
  scene_ = *parsed;
  return true;
}

bool ExportPanel::write_file(const std::string& path,
                             const std::string& content,
                             std::string* why) const {
  std::ofstream out(path, std::ios::binary);
  if (!out) {
    *why = "写不出文件: " + path;
    return false;
  }
  out << content;
  // 写完检查流状态（第五轮 P3-8）：磁盘满时旧实现仍报"已导出"
  out.flush();
  if (!out.good()) {
    *why = "写入未完成（磁盘满或 IO 错误）: " + path;
    return false;
  }
  return true;
}

}  // namespace genealogy::gui

namespace genealogy::gui {

int ExportPanel::write_pages(const std::vector<std::string>& pages,
                             const std::string& base_path,
                             std::string* why) const {
  if (pages.empty()) {
    *why = "没有可写出的页";
    return -1;
  }
  if (pages.size() == 1) {
    if (!write_file(base_path, pages[0], why)) {
      return -1;
    }
    return 1;
  }
  const auto dot = base_path.find_last_of('.');
  const std::string stem =
      dot == std::string::npos ? base_path : base_path.substr(0, dot);
  const std::string ext =
      dot == std::string::npos ? std::string{} : base_path.substr(dot);
  int written = 0;
  for (std::size_t i = 0; i < pages.size(); ++i) {
    const std::string path =
        stem + "-p" + std::to_string(i + 1) + ext;
    if (!write_file(path, pages[i], why)) {
      return -1;
    }
    ++written;
  }
  return written;
}

bool ExportPanel::generate_pdf(const std::string& markup,
                               const std::string& preset,
                               const std::string& body_size,
                               const std::string& title,
                               const std::string& out_path, int* page_count,
                               std::string* why) const {
  auto parsed = genealogy::io::parse_markup(markup);
  if (!parsed) {
    *why = parsed.error().message();
    return false;
  }
  genealogy::io::LayoutOptions opt;
  opt.preset = preset.empty() ? "guji_classic" : preset;
  opt.book_title = title.empty() ? "家谱" : title;
  opt.content = parsed->nodes;
  if (!body_size.empty()) {
    auto geo = genealogy::io::geometry_for_preset(opt.preset);
    if (geo) {
      auto pj = genealogy::io::layout_preset_json(opt.preset);
      if (pj) {
        auto j = nlohmann::json::parse(*pj, nullptr, false);
        if (!j.is_discarded()) {
          j["typography"]["body_size"] = body_size;
          opt.geometry_override = genealogy::io::LayoutGeometry::from_preset(j);
        }
      }
    }
  }
  genealogy::io::PageLayoutOptions pl;
  pl.source = opt.content;
  if (opt.geometry_override) {
    pl.geometry = *opt.geometry_override;
  } else {
    auto g = genealogy::io::geometry_for_preset(opt.preset);
    if (!g) {
      *why = g.error().message();
      return false;
    }
    pl.geometry = *g;
  }
  auto layout = genealogy::io::paginate_content(pl);
  if (!layout) {
    *why = layout.error().message();
    return false;
  }
  std::vector<genealogy::io::LayoutOptions> pdf_pages;
  for (std::size_t i = 0; i < layout->pages.size(); ++i) {
    genealogy::io::LayoutOptions po = opt;
    po.page_number = static_cast<int>(i + 1);
    po.total_pages = static_cast<int>(layout->pages.size());
    po.content = layout->pages[i].nodes;
    pdf_pages.push_back(std::move(po));
  }
  if (page_count) *page_count = static_cast<int>(pdf_pages.size());
  // TTF 定位与生成书路径同一策略：exe 同目录 fonts/ → cwd assets/fonts
  std::error_code ec;
  std::filesystem::path font_path;
  for (const auto& cand :
       {std::filesystem::path("fonts") / "NotoSansSC-Regular.ttf",
        std::filesystem::path("assets/fonts") / "NotoSansSC-Regular.ttf"}) {
    if (std::filesystem::exists(cand, ec)) { font_path = cand; break; }
  }
  if (font_path.empty()) {
    *why = "找不到 TTF 字体 NotoSansSC-Regular.ttf（PDF 嵌入需要 TrueType 形态）";
    return false;
  }
  auto pdf = genealogy::io::export_book_pdf(pdf_pages, font_path.string(),
                                            out_path);
  if (!pdf) {
    *why = pdf.error().message();
    return false;
  }
  return true;
}

}  // namespace genealogy::gui
