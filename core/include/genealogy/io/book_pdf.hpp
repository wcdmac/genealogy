#pragma once

// PDF 直出（第五批）：古籍版式页序列 → 单个 PDF 文件（libharu，Zlib 许可）。
//
// 为什么是 libharu：Zlib 许可与项目约束一致（禁 Qt/LGPL/GPL）；罗盘式依赖
// 只加一个静态库。字体嵌入用 TTF 形态（assets/fonts/NotoSansSC-Regular.ttf，
// OFL）——思源 OTF 是 CFF 轮廓，libharu 的 TrueType 装载器不支持。
//
// 版式几何与 SVG 渲染器同源：同一 paginate_content 分页 + 同一 TextCursor
// 游标推进，逐字符放置（PDF 无原生竖排，按字符基线定位等价实现）。
// 装饰要素（栏线/版心/鱼尾/象鼻/书耳/界行/装订线）按预设参数复刻；
// 花瓣/云头鱼尾曲线在 PDF 中退化为直线表达（已注释）。

#include <string>
#include <vector>

#include <genealogy/error.hpp>
#include <genealogy/io/layout_geometry.hpp>
#include <genealogy/io/layout_svg.hpp>  // LayoutOptions

namespace genealogy::io {

// pages：分页产物（每页一份 LayoutOptions，page_number/total_pages 已填）。
// font_path：TTF 字体文件（嵌入 PDF）。
// out_path：输出 PDF 路径（已存在则覆盖）。
Result<void> export_book_pdf(const std::vector<LayoutOptions>& pages,
                             const std::string& font_path,
                             const std::string& out_path);

}  // namespace genealogy::io
