#include "adapters/render_gl/image_buffer.hpp"
#include "ui/layout.hpp"
#include "ui/layout_lint.hpp"
#include "ui/scene_registry.hpp"
#include "ui/software_raster.hpp"
#include "ui/ui_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using spectrae::adapters::render_gl::ImageBuffer;
using spectrae::adapters::render_gl::write_png_file;
namespace ui = spectrae::ui;

struct CliOptions {
  std::filesystem::path out_dir = "out/gallery";
};

struct GalleryEntry {
  ui::SceneSpec scene;
  ui::Viewport viewport;
  ui::SceneEvaluation eval;
  std::string image_path;
  ui::RgbaImage thumbnail;
};

bool parse_args(int argc, char** argv, CliOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--out-dir") {
      if (i + 1 >= argc) {
        throw std::invalid_argument("missing value for --out-dir");
      }
      opts.out_dir = argv[++i];
    } else if (arg == "--help" || arg == "-h") {
      std::cout << "Usage: spectrae_gallery [--out-dir DIR]\n";
      return false;
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(arg));
    }
  }
  return true;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 4);
  for (const unsigned char ch : text) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (ch < 0x20U) {
        out += std::format("\\u{:04x}", static_cast<unsigned>(ch));
      } else {
        out.push_back(static_cast<char>(ch));
      }
      break;
    }
  }
  return out;
}

std::string_view input_mode_name(ui::InputMode mode) noexcept {
  switch (mode) {
  case ui::InputMode::Pointer:
    return "pointer";
  case ui::InputMode::Touch:
    return "touch";
  case ui::InputMode::DPad:
    return "dpad";
  }
  return "pointer";
}

std::string format_rgba(ui::ColorRgba c) {
  return std::format("[{}, {}, {}, {}]", c.r, c.g, c.b, c.a);
}

ImageBuffer to_image_buffer(ui::RgbaImage img) {
  return ImageBuffer{img.width, img.height, std::move(img.rgba)};
}

ui::RgbaImage build_contact_sheet(const std::vector<ui::SceneSpec>& scenes,
                                  const std::vector<ui::Viewport>& viewports,
                                  const std::vector<GalleryEntry>& entries) {
  constexpr std::uint32_t kOuterPad = 24;
  constexpr std::uint32_t kRowLabelW = 260;
  constexpr std::uint32_t kHeaderH = 44;
  constexpr std::uint32_t kColGap = 20;
  constexpr std::uint32_t kRowGap = 20;
  constexpr std::uint32_t kCardW = 400;
  constexpr std::uint32_t kCardHeaderH = 26;
  constexpr std::uint32_t kSlotW = 384;
  constexpr std::uint32_t kSlotH = 420;
  constexpr std::uint32_t kCardPad = 8;
  constexpr std::uint32_t kCardH = kCardHeaderH + kSlotH + kCardPad * 2;

  const std::uint32_t cols = static_cast<std::uint32_t>(viewports.size());
  const std::uint32_t rows = static_cast<std::uint32_t>(scenes.size());
  const std::uint32_t sheet_w = kOuterPad * 2 + kRowLabelW + cols * kCardW + (cols - 1U) * kColGap;
  const std::uint32_t sheet_h =
      kOuterPad * 2 + kHeaderH + rows * kCardH + (rows > 0 ? (rows - 1U) * kRowGap : 0U);

  ui::RgbaImage sheet = ui::make_solid_image(sheet_w, sheet_h, {9, 13, 22, 255});

  constexpr ui::ColorRgba kCardBg{20, 29, 47, 255};
  constexpr ui::ColorRgba kSlotBg{12, 18, 30, 255};
  constexpr ui::ColorRgba kBorderOk{51, 65, 85, 255};
  constexpr ui::ColorRgba kBorderFail{239, 68, 68, 255};
  constexpr ui::ColorRgba kTextLight{248, 250, 252, 255};
  constexpr ui::ColorRgba kTextCyan{56, 189, 248, 255};
  constexpr ui::ColorRgba kBadgeOk{22, 163, 74, 255};
  constexpr ui::ColorRgba kBadgeFail{220, 38, 38, 255};

  // Column headers
  for (std::uint32_t c = 0; c < cols; ++c) {
    const std::uint32_t cx = kOuterPad + kRowLabelW + c * (kCardW + kColGap);
    const std::string title =
        std::format("{} ({}x{}{})", viewports[c].name, viewports[c].width, viewports[c].height,
                    viewports[c].text_scale > 1.0F ? ", text 1.3" : "");
    ui::draw_rect_cmd(sheet, ui::DrawRectCmd{
                                 .rect = {static_cast<float>(cx), static_cast<float>(kOuterPad),
                                          static_cast<float>(kCardW), 32.0F},
                                 .fill_rgba = kCardBg,
                                 .border_rgba = kBorderOk,
                                 .border_width = 1.0F,
                                 .corner_radius = 6.0F,
                             });
    ui::draw_text_cmd(sheet, ui::DrawTextCmd{
                                 .text = title,
                                 .x = static_cast<float>(cx + 12U),
                                 .y = static_cast<float>(kOuterPad + 6U),
                                 .max_width = static_cast<float>(kCardW - 24U),
                                 .color_rgba = kTextCyan,
                                 .style = ui::TextStyle::Label,
                             });
  }

  for (std::uint32_t r = 0; r < rows; ++r) {
    const std::uint32_t ry = kOuterPad + kHeaderH + r * (kCardH + kRowGap);
    bool row_ok = true;
    for (std::uint32_t c = 0; c < cols; ++c) {
      row_ok = row_ok && entries[r * cols + c].eval.lint.passed();
    }

    // Row label card
    ui::draw_rect_cmd(
        sheet, ui::DrawRectCmd{
                   .rect = {static_cast<float>(kOuterPad), static_cast<float>(ry),
                            static_cast<float>(kRowLabelW - 14U), static_cast<float>(kCardH)},
                   .fill_rgba = kCardBg,
                   .border_rgba = row_ok ? kBorderOk : kBorderFail,
                   .border_width = 1.5F,
                   .corner_radius = 8.0F,
               });
    ui::draw_text_cmd(sheet, ui::DrawTextCmd{
                                 .text = scenes[r].id,
                                 .x = static_cast<float>(kOuterPad + 12U),
                                 .y = static_cast<float>(ry + 18U),
                                 .max_width = static_cast<float>(kRowLabelW - 38U),
                                 .color_rgba = kTextLight,
                                 .style = ui::TextStyle::Caption,
                             });
    ui::draw_rect_cmd(sheet, ui::DrawRectCmd{
                                 .rect = {static_cast<float>(kOuterPad + 12U),
                                          static_cast<float>(ry + 44U), 72.0F, 24.0F},
                                 .fill_rgba = row_ok ? kBadgeOk : kBadgeFail,
                                 .border_rgba = {0, 0, 0, 0},
                                 .border_width = 0.0F,
                                 .corner_radius = 4.0F,
                             });
    ui::draw_text_cmd(sheet, ui::DrawTextCmd{
                                 .text = row_ok ? "OK" : "FAIL",
                                 .x = static_cast<float>(kOuterPad + 24U),
                                 .y = static_cast<float>(ry + 46U),
                                 .max_width = 56.0F,
                                 .color_rgba = kTextLight,
                                 .style = ui::TextStyle::Label,
                             });

    for (std::uint32_t c = 0; c < cols; ++c) {
      const GalleryEntry& entry = entries[r * cols + c];
      const bool ok = entry.eval.lint.passed();
      const std::uint32_t cx = kOuterPad + kRowLabelW + c * (kCardW + kColGap);
      ui::draw_rect_cmd(sheet, ui::DrawRectCmd{
                                   .rect = {static_cast<float>(cx), static_cast<float>(ry),
                                            static_cast<float>(kCardW), static_cast<float>(kCardH)},
                                   .fill_rgba = kCardBg,
                                   .border_rgba = ok ? kBorderOk : kBorderFail,
                                   .border_width = 1.5F,
                                   .corner_radius = 8.0F,
                               });

      const std::string card_label =
          std::format("{} [{}]", entry.viewport.name, ok ? "OK" : "FAIL");
      ui::draw_text_cmd(sheet, ui::DrawTextCmd{
                                   .text = card_label,
                                   .x = static_cast<float>(cx + 10U),
                                   .y = static_cast<float>(ry + 4U),
                                   .max_width = static_cast<float>(kCardW - 20U),
                                   .color_rgba = kTextLight,
                                   .style = ui::TextStyle::Label,
                               });

      const std::uint32_t slot_x = cx + kCardPad;
      const std::uint32_t slot_y = ry + kCardHeaderH + kCardPad;
      ui::draw_rect_cmd(sheet, ui::DrawRectCmd{
                                   .rect = {static_cast<float>(slot_x), static_cast<float>(slot_y),
                                            static_cast<float>(kSlotW), static_cast<float>(kSlotH)},
                                   .fill_rgba = kSlotBg,
                                   .border_rgba = {0, 0, 0, 0},
                                   .border_width = 0.0F,
                                   .corner_radius = 0.0F,
                               });

      const std::uint32_t tx = slot_x + (kSlotW - entry.thumbnail.width) / 2U;
      const std::uint32_t ty = slot_y + (kSlotH - entry.thumbnail.height) / 2U;
      ui::blit_image(sheet, entry.thumbnail, tx, ty);
    }
  }

  return sheet;
}

std::string format_manifest_json(const std::vector<ui::SceneSpec>& scenes,
                                 const std::vector<ui::Viewport>& viewports,
                                 const std::vector<GalleryEntry>& entries,
                                 const std::string& contact_sheet_path,
                                 std::size_t total_violations) {
  std::ostringstream os;
  const bool overall_ok = (total_violations == 0U);
  os << "{\n";
  os << "  \"status\": \"" << (overall_ok ? "ok" : "fail") << "\",\n";
  os << "  \"scene_count\": " << scenes.size() << ",\n";
  os << "  \"viewport_count\": " << viewports.size() << ",\n";
  os << "  \"entry_count\": " << entries.size() << ",\n";
  os << "  \"total_lint_violations\": " << total_violations << ",\n";
  os << "  \"contact_sheet\": \"" << json_escape(contact_sheet_path) << "\",\n";
  os << "  \"entries\": [\n";

  for (std::size_t idx = 0; idx < entries.size(); ++idx) {
    const GalleryEntry& e = entries[idx];
    const ui::LayoutResult& layout = e.eval.layout;
    const ui::LintReport& lint = e.eval.lint;
    os << "    {\n";
    os << "      \"scene\": \"" << json_escape(e.scene.id) << "\",\n";
    os << "      \"description\": \"" << json_escape(e.scene.description) << "\",\n";
    os << "      \"viewport\": \"" << json_escape(e.viewport.name) << "\",\n";
    os << "      \"input_mode\": \"" << input_mode_name(layout.input_mode) << "\",\n";
    os << "      \"width\": " << e.viewport.width << ",\n";
    os << "      \"height\": " << e.viewport.height << ",\n";
    os << "      \"density_scale\": " << std::format("{:.2f}", e.viewport.density_scale) << ",\n";
    os << "      \"is_tv\": " << (e.viewport.is_tv ? "true" : "false") << ",\n";
    os << "      \"image\": \"" << json_escape(e.image_path) << "\",\n";
    os << "      \"status\": \"" << (lint.passed() ? "ok" : "fail") << "\",\n";
    os << "      \"focused_id\": \"" << json_escape(layout.focused_id) << "\",\n";

    os << "      \"focus_chain\": [";
    for (std::size_t f = 0; f < e.eval.focus_chain.size(); ++f) {
      if (f > 0) {
        os << ", ";
      }
      os << "\"" << json_escape(e.eval.focus_chain[f]) << "\"";
    }
    os << "],\n";

    os << "      \"widgets\": [\n";
    for (std::size_t w = 0; w < layout.widgets.size(); ++w) {
      const ui::WidgetBox& wb = layout.widgets[w];
      os << "        {\n";
      os << "          \"id\": \"" << json_escape(wb.id) << "\",\n";
      os << "          \"label\": \"" << json_escape(wb.label) << "\",\n";
      os << "          \"rect\": {\"x\": " << std::format("{:.1f}", wb.rect.x)
         << ", \"y\": " << std::format("{:.1f}", wb.rect.y)
         << ", \"w\": " << std::format("{:.1f}", wb.rect.w)
         << ", \"h\": " << std::format("{:.1f}", wb.rect.h) << "},\n";
      os << "          \"focusable\": " << (wb.focusable ? "true" : "false") << ",\n";
      os << "          \"touch_target\": " << (wb.touch_target ? "true" : "false") << ",\n";
      os << "          \"visible\": " << (wb.visible ? "true" : "false") << ",\n";
      os << "          \"text_width_px\": " << std::format("{:.1f}", wb.text_width_px) << ",\n";
      os << "          \"available_text_width_px\": "
         << std::format("{:.1f}", wb.available_text_width_px) << ",\n";
      os << "          \"fg_rgba\": " << format_rgba(wb.fg_rgba) << ",\n";
      os << "          \"bg_rgba\": " << format_rgba(wb.bg_rgba) << "\n";
      os << "        }" << (w + 1 < layout.widgets.size() ? "," : "") << "\n";
    }
    os << "      ],\n";

    os << "      \"focus_links\": [\n";
    for (std::size_t l = 0; l < layout.focus_links.size(); ++l) {
      const ui::FocusLink& fl = layout.focus_links[l];
      os << "        {\"from\": \"" << json_escape(fl.from) << "\", \"up\": \""
         << json_escape(fl.up) << "\", \"down\": \"" << json_escape(fl.down) << "\", \"left\": \""
         << json_escape(fl.left) << "\", \"right\": \"" << json_escape(fl.right) << "\"}"
         << (l + 1 < layout.focus_links.size() ? "," : "") << "\n";
    }
    os << "      ],\n";

    os << "      \"lints\": {\n";
    os << "        \"text_overflow\": " << (lint.text_overflow_ok ? "true" : "false") << ",\n";
    os << "        \"tv_overscan\": " << (lint.tv_overscan_ok ? "true" : "false") << ",\n";
    os << "        \"focus_reachability\": " << (lint.focus_reachability_ok ? "true" : "false")
       << ",\n";
    os << "        \"touch_target_size\": " << (lint.touch_target_size_ok ? "true" : "false")
       << ",\n";
    os << "        \"contrast_ratio\": " << (lint.contrast_ratio_ok ? "true" : "false") << ",\n";
    os << "        \"violation_count\": " << lint.violations.size() << ",\n";
    os << "        \"violations\": [";
    for (std::size_t v = 0; v < lint.violations.size(); ++v) {
      if (v > 0) {
        os << ", ";
      }
      const ui::LintViolation& lv = lint.violations[v];
      os << "{\"rule\": \"" << ui::lint_rule_name(lv.rule) << "\", \"widget_id\": \""
         << json_escape(lv.widget_id) << "\", \"message\": \"" << json_escape(lv.message) << "\"}";
    }
    os << "]\n";
    os << "      }\n";
    os << "    }" << (idx + 1 < entries.size() ? "," : "") << "\n";
  }

  os << "  ]\n";
  os << "}\n";
  return os.str();
}

} // namespace

int main(int argc, char** argv) {
  try {
    CliOptions opts;
    if (!parse_args(argc, argv, opts)) {
      return 0;
    }

    std::filesystem::create_directories(opts.out_dir);

    const std::vector<ui::SceneSpec> scenes = ui::default_scenes();
    const std::vector<ui::Viewport> viewports = ui::default_viewports();
    std::vector<GalleryEntry> entries;
    entries.reserve(scenes.size() * viewports.size());

    std::size_t total_violations = 0;
    constexpr std::uint32_t kSlotW = 384;
    constexpr std::uint32_t kSlotH = 420;

    for (const ui::SceneSpec& scene : scenes) {
      for (const ui::Viewport& vp : viewports) {
        ui::SceneEvaluation eval = ui::evaluate_scene(scene, vp);
        total_violations += eval.lint.violations.size();

        const ui::RgbaImage frame =
            ui::render_gallery_frame(eval.layout, ui::animation_values(scene.state));
        const std::filesystem::path img_path = opts.out_dir / (scene.id + "__" + vp.name + ".png");
        if (!write_png_file(img_path, to_image_buffer(frame))) {
          throw std::runtime_error("failed to write gallery PNG: " + img_path.string());
        }

        std::uint32_t thumb_w = kSlotW;
        std::uint32_t thumb_h = kSlotH;
        if (std::uint64_t{vp.width} * kSlotH > std::uint64_t{kSlotW} * vp.height) {
          thumb_h = std::max(
              1U, static_cast<std::uint32_t>((std::uint64_t{vp.height} * kSlotW) / vp.width));
        } else {
          thumb_w = std::max(
              1U, static_cast<std::uint32_t>((std::uint64_t{vp.width} * kSlotH) / vp.height));
        }
        ui::RgbaImage thumb = ui::downsample_image(frame, thumb_w, thumb_h);

        entries.push_back(GalleryEntry{
            .scene = scene,
            .viewport = vp,
            .eval = std::move(eval),
            .image_path = img_path.generic_string(),
            .thumbnail = std::move(thumb),
        });
      }
    }

    const ui::RgbaImage sheet = build_contact_sheet(scenes, viewports, entries);
    const std::filesystem::path sheet_path = opts.out_dir / "contact_sheet.png";
    if (!write_png_file(sheet_path, to_image_buffer(sheet))) {
      throw std::runtime_error("failed to write contact sheet PNG: " + sheet_path.string());
    }

    const std::filesystem::path manifest_path = opts.out_dir / "manifest.json";
    {
      std::ofstream out(manifest_path);
      if (!out) {
        throw std::runtime_error("failed to write manifest JSON: " + manifest_path.string());
      }
      out << format_manifest_json(scenes, viewports, entries, sheet_path.generic_string(),
                                  total_violations);
    }

    std::cout << "spectrae_gallery: " << (total_violations == 0 ? "ok" : "fail")
              << " entries=" << entries.size() << " violations=" << total_violations
              << " sheet=" << sheet_path.generic_string() << '\n';
    for (const GalleryEntry& e : entries) {
      for (const ui::LintViolation& v : e.eval.lint.violations) {
        std::cout << "  FAIL [" << e.scene.id << "/" << e.viewport.name << "] "
                  << ui::lint_rule_name(v.rule) << " (" << v.widget_id << "): " << v.message
                  << '\n';
      }
    }
    return total_violations == 0 ? 0 : 1;
  } catch (const std::exception& ex) {
    std::cerr << "spectrae_gallery error: " << ex.what() << '\n';
    return 1;
  }
}
