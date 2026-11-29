// PDF 直出端到端测试（第五批）：分页产物 → libharu → 文件结构断言。
// 字体用仓库随包 NotoSansSC TTF（从测试工作目录上溯定位仓库根）。
#include <catch2/catch_test_macros.hpp>

#include <genealogy/io/book_pdf.hpp>
#include <genealogy/io/layout_svg.hpp>
#include <genealogy/io/page_layout.hpp>
#include <genealogy/util/utf8.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::filesystem::path find_repo_font() {
  auto dir = std::filesystem::current_path();
  for (int depth = 0; depth < 6; ++depth) {
    const auto cand = dir / "assets" / "fonts" / "NotoSansSC-Regular.ttf";
    std::error_code ec;
    if (std::filesystem::exists(cand, ec)) return cand;
    if (!dir.has_parent_path()) break;
    dir = dir.parent_path();
  }
  return {};
}

std::string read_file(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

}  // namespace

TEST_CASE("PDF 直出：多页产物结构与字体嵌入", "[io][pdf]") {
  const auto font = find_repo_font();
  if (font.empty()) {
    // 字体不可达（如打包测试环境）时跳过而不是失败
    SKIP("未找到 NotoSansSC-Regular.ttf");
  }

  // 标记文本：正文 + 夹注 + 专名线 + 强制分页，覆盖两条管线共享的元素
  std::vector<genealogy::io::MarkupNode> nodes;
  genealogy::io::MarkupNode title;
  title.kind = genealogy::io::MarkupKind::Section;
  title.text = "序";
  nodes.push_back(title);
  genealogy::io::MarkupNode body;
  body.kind = genealogy::io::MarkupKind::Text;
  for (int i = 0; i < 40; ++i) body.text += "世祖容公世居陇西";
  nodes.push_back(body);
  genealogy::io::MarkupNode note;
  note.kind = genealogy::io::MarkupKind::Note;
  note.text = "原谱注：长子传家次子承业";
  nodes.push_back(note);
  genealogy::io::MarkupNode page2;
  page2.kind = genealogy::io::MarkupKind::PageBreak;
  nodes.push_back(page2);
  genealogy::io::MarkupNode body2;
  body2.kind = genealogy::io::MarkupKind::Text;
  body2.text = "卷二二世祖承业公世居陇西";
  nodes.push_back(body2);

  genealogy::io::PageLayoutOptions pl;
  pl.source = nodes;
  auto geo = genealogy::io::geometry_for_preset("guji_classic");
  REQUIRE(geo.has_value());
  pl.geometry = *geo;
  auto layout = genealogy::io::paginate_content(pl);
  REQUIRE(layout.has_value());
  CHECK(layout->pages.size() == 2);  // 〔页〕强制分页生效

  std::vector<genealogy::io::LayoutOptions> pdf_pages;
  for (std::size_t i = 0; i < layout->pages.size(); ++i) {
    genealogy::io::LayoutOptions opt;
    opt.preset = "guji_classic";
    opt.book_title = "冒烟谱";
    opt.volume_title = "卷一";
    opt.page_number = static_cast<int>(i + 1);
    opt.total_pages = static_cast<int>(layout->pages.size());
    opt.content = layout->pages[i].nodes;
    opt.geometry_override = *geo;
    pdf_pages.push_back(std::move(opt));
  }

  const auto out = std::filesystem::temp_directory_path() /
                   ("genealogy-pdf-test-" +
                    std::to_string(std::chrono::steady_clock::now()
                                       .time_since_epoch()
                                       .count()) +
                    ".pdf");
  auto r = genealogy::io::export_book_pdf(pdf_pages, font.string(),
                                          out.string());
  REQUIRE(r.has_value());

  const std::string bytes = read_file(out);
  CHECK(bytes.size() > 10000);  // 字体子集嵌入后不该是空壳
  CHECK(bytes.substr(0, 8) == "%PDF-1.3");
  CHECK(bytes.find("%%EOF") != std::string::npos);
  CHECK(bytes.find("/Font") != std::string::npos);  // 字体注册
  std::size_t page_marks = 0;
  for (std::size_t pos = 0; (pos = bytes.find("/Type /Page", pos)) !=
                            std::string::npos;
       pos += 11) {
    ++page_marks;
  }
  CHECK(page_marks >= 1);

  std::error_code ec;
  std::filesystem::remove(out, ec);
}
