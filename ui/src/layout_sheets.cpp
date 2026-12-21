#include "layout_parts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The sheets that replace the controls.
namespace spectrae::ui::detail {
namespace {

constexpr std::array<LibraryFilter, 5> kLibraryFilters{
    LibraryFilter::All,  LibraryFilter::Liked, LibraryFilter::Calm,
    LibraryFilter::Flow, LibraryFilter::Wild,
};

constexpr std::size_t kGridColumns = 2;
// Below this height the tall sheets (Library, Settings) drop what is not content.
constexpr float kShortHeightDp = 480.0F;
// Tallest side panel in the wide dock, so that its header stays within reach of the controls.
constexpr float kWideDockPanelMaxHeightDp = 600.0F;
// Narrowest chip strip that may share the header row of a short library.
constexpr float kMinInlineChipsWidthDp = 160.0F;

bool is_short(const Frame& f) {
  return f.form != FormFactor::Tv && f.safe.h < f.px(kShortHeightDp);
}

std::string_view sheet_title(UiScreen screen) {
  switch (screen) {
  case UiScreen::None:
  case UiScreen::Controls:
    break;
  case UiScreen::Library:
    return "Library";
  case UiScreen::Mood:
    return "What plays next";
  case UiScreen::More:
    return "More";
  case UiScreen::Settings:
    return "Settings";
  case UiScreen::FirstRun:
    return "Spectrae";
  case UiScreen::NoSound:
    return "No sound yet";
  case UiScreen::SoundSource:
    return "Listening to";
  case UiScreen::About:
    return "About";
  }
  return "";
}

// Where a sheet may go: all of it for the tall ones, its bottom for the short ones.
Rect sheet_area(const Frame& f) {
  const UiScreen screen = f.state.screen;
  if (screen == UiScreen::FirstRun) {
    return f.safe;
  }
  if (f.form == FormFactor::Tv) {
    const float width = std::min(f.px(440.0F), f.safe.w);
    return {f.safe.x + f.safe.w - width, f.safe.y, width, f.safe.h};
  }
  if (f.form == FormFactor::Dock) {
    return f.safe;
  }
  // A panel on the right, with the visual running beside it.
  const bool phone_landscape = f.form == FormFactor::Bar && !f.pointer();
  const float margin = f.px(phone_landscape ? 12.0F : 16.0F);
  const float widest = f.form == FormFactor::WideDock ? 400.0F : 440.0F;
  const float width = std::min(f.px(widest), f.safe.w * 0.5F);
  float height = std::max(0.0F, f.safe.h - 2.0F * margin);
  if (f.form == FormFactor::WideDock) {
    height = std::min(height, f.px(kWideDockPanelMaxHeightDp));
  }
  return {f.safe.x + f.safe.w - margin - width, f.safe.y + f.safe.h - margin - height, width,
          height};
}

TextStyle header_style(const Frame& f) {
  if (f.form == FormFactor::Tv) {
    return TextStyle::TvRowTitle;
  }
  const UiScreen screen = f.state.screen;
  const bool tall = screen == UiScreen::Library || screen == UiScreen::Settings;
  return tall && !is_short(f) ? TextStyle::Title : TextStyle::SheetTitle;
}

} // namespace

// Greedily wraps `text` on spaces into lines fitting `max_width` pixels.
std::vector<std::string> wrap_lines(TextStyle style, std::string_view text, float max_width,
                                    float density) {
  std::vector<std::string> lines;
  if (text.empty() || max_width <= 0.0F) {
    return lines;
  }
  std::string current;
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') {
      ++pos;
    }
    if (pos >= text.size()) {
      break;
    }
    const std::size_t end = text.find(' ', pos);
    const std::string_view word =
        end == std::string_view::npos ? text.substr(pos) : text.substr(pos, end - pos);
    const std::string candidate =
        current.empty() ? std::string(word) : current + " " + std::string(word);
    if (current.empty() || measure_text(style, candidate, density) <= max_width) {
      current = candidate;
    } else {
      lines.push_back(std::move(current));
      current = std::string(word);
    }
    pos = end == std::string_view::npos ? text.size() : end + 1U;
  }
  if (!current.empty()) {
    lines.push_back(std::move(current));
  }
  return lines;
}

namespace {

// A settings row's subtitle: `<id>_subtitle`, then `<id>_subtitle_1` for a second line. The lines
// name the row's control as `focus_owner`, which reads the whole subtitle out in one piece.
void add_subtitle_lines(Frame& f, std::string_view id, const std::vector<std::string>& lines,
                        float x, float y, float width, float line_h, TextStyle style, float density,
                        const Rect& clip) {
  for (std::size_t i = 0; i < lines.size(); ++i) {
    std::string line_id = std::string(id) + "_subtitle";
    if (i > 0U) {
      line_id += "_" + std::to_string(i);
    }
    WidgetBox sub = text_box(std::move(line_id), lines[i],
                             {x, y + static_cast<float>(i) * line_h, width, line_h},
                             f.theme.ink_secondary, style, density);
    sub.clip_rect = clip;
    sub.focus_owner = std::string(id);
    f.add(std::move(sub));
  }
}

} // namespace

void add_wrapped(Frame& f, std::string_view id_prefix, const std::vector<std::string>& lines,
                 float x, float& y, float width, float line_h, ColorRgba color, TextStyle style,
                 float density) {
  for (std::size_t i = 0; i < lines.size(); ++i) {
    f.add(text_box(std::string(id_prefix) + "_" + std::to_string(i), lines[i],
                   {x, y, width, line_h}, color, style, density));
    y += line_h;
  }
}

namespace {

void layout_first_run_switch(Frame& f, float x, float y, float width, float height) {
  const bool on = f.state.skip_flashing;
  const float track_w = f.px(52.0F);
  const float track_h = f.px(30.0F);
  const float knob = f.px(24.0F);
  const float knob_pad = (track_h - knob) * 0.5F;
  const float gap = f.px(12.0F);
  const float text_w = std::max(0.0F, width - track_w - gap);
  const std::string_view label = "Skip flashing visuals";
  const std::string_view desc = "Leaves out most fast, strobing ones";
  const float label_density =
      fit_density(TextStyle::Body, label, text_w, f.text, std::min(f.dp, f.text));
  const float desc_density =
      fit_density(TextStyle::Secondary, desc, text_w, f.text, std::min(f.dp, f.text) * 0.85F);
  const float label_h = line_height(TextStyle::Body, label_density);
  const float desc_h = line_height(TextStyle::Secondary, desc_density);
  const float text_top = y + (height - (label_h + desc_h)) * 0.5F;

  WidgetBox target =
      button_box("skip_flashing", on ? "Skip flashing visuals, on" : "Skip flashing visuals, off",
                 {x, y, width, height}, f.theme.ink, f.px(f.theme.radius_card));
  f.add(std::move(target));
  f.add(text_box("skip_flashing_label", label, {x, text_top, text_w, label_h}, f.theme.ink,
                 TextStyle::Body, label_density));
  f.add(text_box("skip_flashing_desc", desc, {x, text_top + label_h, text_w, desc_h},
                 f.theme.ink_secondary, TextStyle::Secondary, desc_density));

  const float track_x = x + width - track_w;
  const float track_y = y + (height - track_h) * 0.5F;
  WidgetBox track = fill_box("skip_flashing_track", {track_x, track_y, track_w, track_h},
                             on ? f.theme.accent : f.theme.raised, track_h * 0.5F);
  track.passive = true;
  f.add(std::move(track));
  const float knob_x = on ? track_x + track_w - knob_pad - knob : track_x + knob_pad;
  WidgetBox knob_box = fill_box("skip_flashing_knob", {knob_x, track_y + knob_pad, knob, knob},
                                f.theme.ink, knob * 0.5F);
  knob_box.passive = true;
  f.add(std::move(knob_box));
}

WidgetBox action_button(std::string id, std::string_view label, Rect rect, ColorRgba fg,
                        ColorRgba bg, TextStyle style, float density) {
  WidgetBox box = text_box(std::move(id), label, rect, fg, style, density, true);
  box.accessible_label = std::string(label);
  box.bg_rgba = bg;
  box.corner_radius = rect.h * 0.5F;
  box.passive = false;
  box.focusable = true;
  box.touch_target = true;
  return box;
}

Rect layout_first_run(Frame& f) {
  f.result.library_scroll = {};
  // Explicit backdrop widget so layout_lint sees theme.solid behind all text and buttons.
  f.add(fill_box("first_run_backdrop", f.safe, f.theme.solid, 0.0F));
  const bool desktop = f.pointer();
  const bool tv = f.form == FormFactor::Tv;
  const float safe_h_dp = f.safe.h / f.dp;
  const bool two_col = !tv && f.width_dp >= 600.0F && safe_h_dp < 520.0F;

  const std::string_view title_text = "Let the visuals hear your music";
  const std::string_view body_text =
      "Your device will ask for microphone access. Spectrae needs it to follow what's playing. "
      "Sound stays on this device.";
  const std::string_view warning_text =
      "Some visuals flash quickly and may trigger seizures in people with photosensitive epilepsy.";
  const std::string_view primary_text = desktop ? "Start" : "Allow and start";
  const std::string_view secondary_text = "Try it with a demo beat";

  const float pad = f.px(f.width_dp < 380.0F ? 16.0F : 24.0F);
  const float max_card_w = two_col ? std::min(f.safe.w, f.px(820.0F))
                           : tv    ? std::min(f.safe.w, f.px(640.0F))
                                   : std::min(f.safe.w, f.px(460.0F));
  const float card_x = f.safe.x + (f.safe.w - max_card_w) * 0.5F;
  const float inner_w = std::max(0.0F, max_card_w - 2.0F * pad);
  const float col_gap = f.px(28.0F);
  const float left_w = two_col ? (inner_w - col_gap) * 0.53F : inner_w;
  const float right_w = two_col ? inner_w - col_gap - left_w : inner_w;

  const TextStyle title_style = TextStyle::Title;
  const TextStyle body_style = TextStyle::Paragraph;
  const TextStyle warn_style = TextStyle::Body;
  const float logo_size = f.px(two_col ? 40.0F : f.width_dp < 380.0F ? 44.0F : 56.0F);
  const float default_gap = f.px(two_col ? 10.0F : 16.0F);
  const float min_gap = f.px(6.0F);
  const float left_gaps_n = desktop ? 1.0F : 3.0F;
  const float right_gaps_n = desktop ? 1.0F : 2.0F;
  const float avail_h = std::max(0.0F, f.safe.h - 2.0F * pad);

  // Shrink text slightly only when the screen is too short for the wrapped copy at full text scale
  // (e.g. phone landscape at text scale 1.3).
  float text_d = f.text;
  std::vector<std::string> title_lines;
  std::vector<std::string> body_lines;
  std::vector<std::string> warn_lines;
  float title_lh = 0.0F;
  float body_lh = 0.0F;
  float warn_lh = 0.0F;
  float left_raw = 0.0F;
  float switch_h = 0.0F;
  float primary_h = 0.0F;
  float secondary_h = 0.0F;
  float controls_h = 0.0F;
  const float min_d = std::min(f.dp, f.text) * (two_col ? 0.85F : 1.0F);
  for (int attempt = 0; attempt < 8; ++attempt) {
    title_lh = line_height(title_style, text_d);
    body_lh = line_height(body_style, text_d);
    warn_lh = line_height(warn_style, text_d);
    title_lines =
        desktop ? std::vector<std::string>{} : wrap_lines(title_style, title_text, left_w, text_d);
    body_lines =
        desktop ? std::vector<std::string>{} : wrap_lines(body_style, body_text, left_w, text_d);
    warn_lines = wrap_lines(warn_style, warning_text, left_w, text_d);
    const float title_h = static_cast<float>(title_lines.size()) * title_lh;
    const float body_h = static_cast<float>(body_lines.size()) * body_lh;
    const float warn_h = static_cast<float>(warn_lines.size()) * warn_lh;
    left_raw = logo_size + title_h + body_h + warn_h;
    switch_h = std::max(f.px(52.0F), line_height(TextStyle::Body, text_d) +
                                         line_height(TextStyle::Secondary, text_d) + f.px(8.0F));
    primary_h = std::max(f.px(52.0F), line_height(TextStyle::Label, text_d) + f.px(16.0F));
    secondary_h = std::max(f.px(48.0F), line_height(TextStyle::Label, text_d) + f.px(12.0F));
    controls_h = switch_h + (desktop ? primary_h : primary_h + secondary_h);
    const float needed_h =
        two_col ? std::max(left_raw + left_gaps_n * min_gap, controls_h + right_gaps_n * min_gap)
                : left_raw + controls_h + (left_gaps_n + right_gaps_n + 1.0F) * min_gap;
    if (needed_h <= avail_h || text_d <= min_d) {
      break;
    }
    text_d = std::max(min_d, text_d * 0.92F);
  }

  const float gap =
      two_col ? std::clamp(std::min((avail_h - left_raw) / left_gaps_n,
                                    (avail_h - controls_h) / right_gaps_n),
                           min_gap, default_gap)
              : std::clamp((avail_h - left_raw - controls_h) / (left_gaps_n + right_gaps_n + 1.0F),
                           min_gap, default_gap);
  const float left_h = left_raw + left_gaps_n * gap;
  const float right_h = controls_h + right_gaps_n * gap;
  const float content_h = two_col ? std::max(left_h, right_h) : left_h + gap + right_h;
  const float start_y = f.safe.y + std::max(pad, (f.safe.h - content_h) * 0.5F);

  const float left_x = card_x + pad;
  float ly = two_col ? start_y + (content_h - left_h) * 0.5F : start_y;
  f.add(icon_box("first_run_logo", IconId::Logo, {left_x, ly, logo_size, logo_size}, f.theme.ink,
                 logo_size));
  ly += logo_size + gap;
  if (!desktop) {
    add_wrapped(f, "first_run_title", title_lines, left_x, ly, left_w, title_lh, f.theme.ink,
                title_style, text_d);
    ly += gap;
    add_wrapped(f, "first_run_body", body_lines, left_x, ly, left_w, body_lh, f.theme.ink_secondary,
                body_style, text_d);
    ly += gap;
  }
  add_wrapped(f, "first_run_warning", warn_lines, left_x, ly, left_w, warn_lh, f.theme.ink,
              warn_style, text_d);

  const float right_x = two_col ? left_x + left_w + col_gap : left_x;
  float ry = two_col ? start_y + (content_h - right_h) * 0.5F : ly + gap;
  layout_first_run_switch(f, right_x, ry, right_w, switch_h);
  ry += switch_h + gap;

  const float primary_d = fit_density(TextStyle::Label, primary_text, right_w - f.px(24.0F), text_d,
                                      std::min(f.dp, text_d));
  f.add(action_button("allow_and_start", primary_text, {right_x, ry, right_w, primary_h},
                      f.theme.ink_on_accent, f.theme.accent, TextStyle::Label, primary_d));
  ry += primary_h + gap;

  std::vector<FocusLink>& links = f.result.focus_links;
  if (desktop) {
    links.push_back(FocusLink{.from = "skip_flashing", .down = "allow_and_start"});
    links.push_back(FocusLink{.from = "allow_and_start", .up = "skip_flashing"});
  } else {
    const float secondary_d = fit_density(TextStyle::Label, secondary_text, right_w - f.px(24.0F),
                                          text_d, std::min(f.dp, text_d));
    f.add(action_button("demo_beat", secondary_text, {right_x, ry, right_w, secondary_h},
                        f.theme.ink, {0, 0, 0, 0}, TextStyle::Label, secondary_d));
    links.push_back(FocusLink{.from = "skip_flashing", .down = "allow_and_start"});
    links.push_back(
        FocusLink{.from = "allow_and_start", .up = "skip_flashing", .down = "demo_beat"});
    links.push_back(FocusLink{.from = "demo_beat", .up = "allow_and_start"});
  }
  f.result.initial_focus_id = "allow_and_start";
  return f.safe;
}

Rect layout_no_sound(Frame& f) {
  f.result.library_scroll = {};
  const bool tv = f.form == FormFactor::Tv;
  const bool missing = f.state.audio_permission_missing;
  const bool has_alt_button = missing || !tv;

  const std::string_view title_text = "No sound yet";
  const std::string_view body_text =
      missing ? "Spectrae needs microphone access to hear your music."
              : "Play something in any music app. The visuals join in by themselves.";
  const std::string_view alt_text = missing ? "Allow access" : "Use microphone";
  const std::string_view ok_text = "Got it";

  Rect area = sheet_area(f);
  if (f.form == FormFactor::Dock) {
    const float margin = f.px(f.width_dp < 380.0F ? 8.0F : 16.0F);
    const float bottom = f.px(20.0F);
    area = {f.safe.x + margin, f.safe.y + margin, std::max(0.0F, f.safe.w - 2.0F * margin),
            std::max(0.0F, f.safe.h - margin - bottom)};
  }

  const float pad = f.px(20.0F);
  const float gap = f.px(14.0F);
  const float btn_gap = f.px(10.0F);
  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  const float icon_size = f.px(24.0F);
  const float icon_gap = f.px(10.0F);
  const float title_w = std::max(0.0F, inner_w - icon_size - icon_gap);
  const float title_d =
      fit_density(TextStyle::Prompt, title_text, title_w, f.text, std::min(f.dp, f.text));
  const float header_h = std::max(icon_size, line_height(TextStyle::Prompt, title_d));
  const float body_lh = line_height(TextStyle::Paragraph, f.text);
  const std::vector<std::string> body_lines =
      wrap_lines(TextStyle::Paragraph, body_text, inner_w, f.text);
  const float body_h = static_cast<float>(body_lines.size()) * body_lh;

  const float btn_h = std::max(f.px(48.0F), line_height(TextStyle::Label, f.text) + f.px(16.0F));
  const float btn_pad = f.px(24.0F);
  const float alt_needed = measure_text(TextStyle::Label, alt_text, f.text) + btn_pad;
  const float ok_needed = measure_text(TextStyle::Label, ok_text, f.text) + btn_pad;
  const bool side_by_side = has_alt_button && (alt_needed + btn_gap + ok_needed <= inner_w);
  const float buttons_h = !has_alt_button || side_by_side ? btn_h : 2.0F * btn_h + btn_gap;

  const float height = std::min(area.h, 2.0F * pad + header_h + gap + body_h + gap + buttons_h);
  const Rect card{area.x, area.y + area.h - height, area.w, height};
  f.add(fill_box("sheet_panel", card, f.theme.solid, f.px(f.theme.radius_panel)));

  const float x = card.x + pad;
  float y = card.y + pad;
  f.add(icon_box("no_sound_icon", IconId::Mute,
                 {x, y + (header_h - icon_size) * 0.5F, icon_size, icon_size}, f.theme.ink,
                 icon_size));
  f.add(text_box("sheet_header", title_text, {x + icon_size + icon_gap, y, title_w, header_h},
                 f.theme.ink, TextStyle::Prompt, title_d));
  y += header_h + gap;
  add_wrapped(f, "no_sound_body", body_lines, x, y, inner_w, body_lh, f.theme.ink_secondary,
              TextStyle::Paragraph, f.text);
  y += gap;

  std::vector<FocusLink>& links = f.result.focus_links;
  const std::string alt_id = missing ? "allow_access" : "use_microphone";
  const ColorRgba alt_bg = missing ? f.theme.accent : f.theme.raised;
  const ColorRgba alt_fg = missing ? f.theme.ink_on_accent : f.theme.ink;
  if (!has_alt_button) {
    const float ok_d = fit_density(TextStyle::Label, ok_text, inner_w - f.px(16.0F), f.text,
                                   std::min(f.dp, f.text));
    f.add(action_button("got_it", ok_text, {x, y, inner_w, btn_h}, f.theme.ink_on_light,
                        f.theme.ink, TextStyle::Label, ok_d));
    links.push_back(FocusLink{.from = "got_it"});
  } else if (side_by_side) {
    const float half_w = (inner_w - btn_gap) * 0.5F;
    const float alt_w = std::max(half_w, std::min(alt_needed, inner_w - btn_gap - ok_needed));
    const float ok_w = inner_w - btn_gap - alt_w;
    f.add(action_button(alt_id, alt_text, {x, y, alt_w, btn_h}, alt_fg, alt_bg, TextStyle::Label,
                        f.text));
    f.add(action_button("got_it", ok_text, {x + alt_w + btn_gap, y, ok_w, btn_h},
                        f.theme.ink_on_light, f.theme.ink, TextStyle::Label, f.text));
    links.push_back(FocusLink{.from = alt_id, .left = "got_it", .right = "got_it"});
    links.push_back(FocusLink{.from = "got_it", .left = alt_id, .right = alt_id});
  } else {
    const float alt_d = fit_density(TextStyle::Label, alt_text, inner_w - f.px(16.0F), f.text,
                                    std::min(f.dp, f.text));
    const float ok_d = fit_density(TextStyle::Label, ok_text, inner_w - f.px(16.0F), f.text,
                                   std::min(f.dp, f.text));
    f.add(action_button(alt_id, alt_text, {x, y, inner_w, btn_h}, alt_fg, alt_bg, TextStyle::Label,
                        alt_d));
    f.add(action_button("got_it", ok_text, {x, y + btn_h + btn_gap, inner_w, btn_h},
                        f.theme.ink_on_light, f.theme.ink, TextStyle::Label, ok_d));
    links.push_back(FocusLink{.from = alt_id, .down = "got_it"});
    links.push_back(FocusLink{.from = "got_it", .up = alt_id});
  }
  f.result.initial_focus_id = missing ? "allow_access" : "got_it";
  return card;
}

std::string_view empty_library_text(LibraryFilter filter, bool tv) {
  if (filter == LibraryFilter::Liked) {
    return tv ? "Press Up while a visual plays and it shows up here."
              : "Nothing liked yet. Double-tap a visual while it plays and it shows up here.";
  }
  if (filter == LibraryFilter::All) {
    return "No visuals available.";
  }
  return "No visuals in this mood.";
}

std::vector<std::string> wrap_text(TextStyle style, std::string_view text, float max_width,
                                   float density) {
  std::vector<std::string> lines;
  if (text.empty()) {
    return lines;
  }
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') {
      ++pos;
    }
    if (pos >= text.size()) {
      break;
    }
    std::string line;
    while (pos < text.size()) {
      const std::size_t word_end = text.find(' ', pos);
      const std::string_view word =
          word_end == std::string_view::npos ? text.substr(pos) : text.substr(pos, word_end - pos);
      const std::string candidate =
          line.empty() ? std::string(word) : line + " " + std::string(word);
      if (!line.empty() && measure_text(style, candidate, density) > max_width) {
        break;
      }
      line = candidate;
      pos = word_end == std::string_view::npos ? text.size() : word_end + 1U;
      if (max_width <= 0.0F) {
        break;
      }
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

std::string card_accessible_label(const VisualItem& item, bool current, bool show_flashes) {
  std::string label = item.title;
  if (!item.author.empty()) {
    label += ", " + item.author;
  }
  if (current) {
    label += ", playing";
  }
  if (item.liked) {
    label += ", liked";
  }
  if (show_flashes) {
    label += ", flashes";
  }
  return label;
}

void add_sheet_header(Frame& f, const Rect& sheet, float pad, float pad_top, float header_h,
                      float gap, TextStyle title_style, std::string_view header_id) {
  const float height = sheet.h;
  const float pad_y = std::min(pad_top, std::max(0.0F, (height - header_h) * 0.5F));
  const float row_h = std::min(header_h, std::max(0.0F, height - 2.0F * pad_y));
  if (row_h <= 0.0F) {
    return;
  }
  const float close = f.px(48.0F);
  const float close_x = sheet.x + sheet.w - pad - close;
  const Rect title_rect{sheet.x + pad, sheet.y + pad_y,
                        std::max(0.0F, close_x - gap - sheet.x - pad), row_h};
  // A fixed title is never cut: larger text grows it only as far as it fits.
  WidgetBox title = text_box(std::string(header_id), sheet_title(f.state.screen), title_rect,
                             f.theme.ink, title_style,
                             fit_density(title_style, sheet_title(f.state.screen), title_rect.w,
                                         f.text, std::min(f.dp, f.text)));
  title.passive = false; // Cards scrolled under it must not take its click.
  WidgetBox button = button_box("close", "Close", {close_x, sheet.y + pad_y, close, row_h},
                                f.theme.ink, close * 0.5F);
  button.bg_rgba = f.theme.raised;
  button.icon = IconId::Close;
  button.icon_px = f.px(24.0F);
  if (height < 2.0F * pad_top + header_h) {
    title.clip_rect = sheet;
    button.clip_rect = sheet;
  }
  f.add(std::move(title));
  f.add(std::move(button));
}

void add_sheet_chrome(Frame& f, const Rect& sheet, float pad, float header_h, float gap,
                      TextStyle title_style) {
  const bool full_screen = covers_visual(f.state.screen, f.result.viewport);
  f.add(fill_box("sheet_panel", sheet, f.theme.solid,
                 full_screen ? 0.0F : f.px(f.theme.radius_panel)));
  add_sheet_header(f, sheet, pad, pad, header_h, gap, title_style, "sheet_header");
}

// A full-width button centered on one line of text.
WidgetBox sheet_button(const Frame& f, std::string id, std::string_view label, Rect rect,
                       TextStyle style, ColorRgba fg, ColorRgba bg, float text_pad_x, float radius,
                       bool selected) {
  const float avail = std::max(0.0F, rect.w - 2.0F * text_pad_x);
  const float density = fit_density(style, label, avail, f.text, std::min(f.dp, f.text) * 0.65F);
  WidgetBox box = text_box(std::move(id), label, rect, fg, style, density, true);
  box.available_text_width_px = avail;
  box.label = ellipsize(style, label, avail, density);
  box.text_width_px = measure_text(style, box.label, density);
  box.bg_rgba = bg;
  box.corner_radius = radius;
  box.passive = false;
  box.focusable = true;
  box.touch_target = true;
  box.active = selected;
  return box;
}

Rect layout_mood_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const bool compact_y = area.h < f.px(390.0F);
  const float pad = f.px(compact_y ? 14.0F : 16.0F);
  const float gap = f.px(compact_y ? 10.0F : 12.0F);
  const float card_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;
  const TextStyle pill_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const TextStyle pace_label_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float btn_h = std::max(f.px(48.0F), f.line(btn_style) + f.px(16.0F));
  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  constexpr std::string_view kPacePrompt = "Change visual every";
  const float pace_label_density =
      fit_density(pace_label_style, kPacePrompt, inner_w, f.text, std::min(f.dp, f.text) * 0.75F);
  const float pace_label_h = line_height(pace_label_style, pace_label_density);
  const float pace_label_gap = f.px(8.0F);
  const float card_w = std::max(f.px(48.0F), (inner_w - 2.0F * card_gap) / 3.0F);
  const float fixed_h =
      2.0F * pad + header_h + gap + gap + btn_h + gap + pace_label_h + pace_label_gap + btn_h;
  const float max_card_h = std::max(f.px(56.0F), area.h - fixed_h);
  const float card_h = std::clamp(card_w, f.px(56.0F), max_card_h);
  const float height = std::min(area.h, fixed_h + card_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};

  add_sheet_chrome(f, sheet, pad, header_h, card_gap, title_style);

  const float item_x = sheet.x + pad;
  const float card_y = sheet.y + pad + header_h + gap;
  const float radius_card = f.px(f.theme.radius_card);

  struct MoodCardSpec {
    std::string_view id;
    std::string_view pill_id;
    std::string_view label_id;
    std::string_view label;
    core::PlaybackPool pool;
  };
  constexpr std::array<MoodCardSpec, 3> kMoodCards{{
      {"mood_calm", "mood_calm_pill", "mood_calm_label", "Calm", core::PlaybackPool::Calm},
      {"mood_flow", "mood_flow_pill", "mood_flow_label", "Flow", core::PlaybackPool::Flow},
      {"mood_wild", "mood_wild_pill", "mood_wild_label", "Wild", core::PlaybackPool::Wild},
  }};

  const float pill_inset = f.px(8.0F);
  const float pill_pad_x = f.px(10.0F);
  const float pill_pad_y = f.px(4.0F);
  const float max_pill_w = std::max(0.0F, card_w - 2.0F * pill_inset);

  for (std::size_t i = 0; i < kMoodCards.size(); ++i) {
    const MoodCardSpec& spec = kMoodCards[i];
    const Rect card_rect{item_x + static_cast<float>(i) * (card_w + card_gap), card_y, card_w,
                         card_h};
    const bool selected = state.pool == spec.pool;
    WidgetBox card = button_box(std::string(spec.id), std::string(spec.label), card_rect,
                                f.theme.ink, radius_card);
    card.image_key = state.mood_thumbnails[i];
    card.image_placeholder_rgba = f.theme.raised;
    if (card.image_key.empty()) {
      card.bg_rgba = f.theme.raised;
    }
    if (selected) {
      card.border_rgba = f.theme.accent;
      card.border_width = f.px(3.0F);
      card.active = true;
    }
    f.add(std::move(card));

    const float pill_density =
        fit_density(pill_style, spec.label, std::max(0.0F, max_pill_w - 2.0F * pill_pad_x), f.text,
                    std::min(f.dp, f.text) * 0.65F);
    const float pill_text_w = std::ceil(measure_text(pill_style, spec.label, pill_density));
    const float pill_w = std::min(max_pill_w, pill_text_w + 2.0F * pill_pad_x);
    const float pill_h = std::min(std::max(0.0F, card_h - 2.0F * pill_inset),
                                  line_height(pill_style, pill_density) + 2.0F * pill_pad_y);
    const Rect pill_rect{card_rect.x + pill_inset, card_rect.y + card_rect.h - pill_inset - pill_h,
                         pill_w, pill_h};
    WidgetBox pill = fill_box(std::string(spec.pill_id), pill_rect, f.theme.pane, pill_h * 0.5F);
    pill.passive = true;
    f.add(std::move(pill));
    f.add(text_box(std::string(spec.label_id), spec.label, pill_rect, f.theme.ink, pill_style,
                   pill_density, true));
  }

  const float pool_y = card_y + card_h + gap;
  const float pool_w = std::max(f.px(48.0F), (inner_w - card_gap) * 0.5F);
  struct PoolButtonSpec {
    std::string_view id;
    std::string_view label;
    core::PlaybackPool pool;
  };
  constexpr std::array<PoolButtonSpec, 2> kPoolButtons{{
      {"pool_everything", "Everything", core::PlaybackPool::Everything},
      {"pool_liked", "Liked", core::PlaybackPool::Liked},
  }};
  for (std::size_t i = 0; i < kPoolButtons.size(); ++i) {
    const PoolButtonSpec& spec = kPoolButtons[i];
    const bool selected = state.pool == spec.pool;
    f.add(
        sheet_button(f, std::string(spec.id), spec.label,
                     {item_x + static_cast<float>(i) * (pool_w + card_gap), pool_y, pool_w, btn_h},
                     btn_style, selected ? f.theme.ink_on_light : f.theme.ink,
                     selected ? f.theme.ink : f.theme.raised, f.px(8.0F), radius_card, selected));
  }

  const float pace_label_y = pool_y + btn_h + gap;
  f.add(text_box("pace_label", kPacePrompt, {item_x, pace_label_y, inner_w, pace_label_h},
                 f.theme.ink, pace_label_style, pace_label_density));

  const float pace_y = pace_label_y + pace_label_h + pace_label_gap;
  f.add(fill_box("pace_track", {item_x, pace_y, inner_w, btn_h}, f.theme.raised, radius_card));

  struct PaceSpec {
    std::string_view id;
    std::string_view label;
    int seconds;
  };
  constexpr std::array<PaceSpec, 4> kPaces{{
      {"pace_10", "10 s", 10},
      {"pace_20", "20 s", 20},
      {"pace_60", "1 min", 60},
      {"pace_300", "5 min", 300},
  }};
  const float seg_w = inner_w * 0.25F;
  for (std::size_t i = 0; i < kPaces.size(); ++i) {
    const PaceSpec& spec = kPaces[i];
    const bool selected = state.interval_seconds == spec.seconds;
    f.add(sheet_button(f, std::string(spec.id), spec.label,
                       {item_x + static_cast<float>(i) * seg_w, pace_y, seg_w, btn_h}, btn_style,
                       selected ? f.theme.ink_on_light : f.theme.ink,
                       selected ? f.theme.ink : ColorRgba{0, 0, 0, 0}, f.px(4.0F), radius_card,
                       selected));
  }

  rows = {
      {"close"},
      {"mood_calm", "mood_flow", "mood_wild"},
      {"pool_everything", "pool_liked"},
      {"pace_10", "pace_20", "pace_60", "pace_300"},
  };
  f.result.initial_focus_id = "mood_calm";
  return sheet;
}

Rect layout_more_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const float pad = f.px(16.0F);
  const float row_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));

  struct MoreRowSpec {
    std::string_view id;
    IconId icon;
    std::string_view title;
    std::string_view subtitle;
    bool enabled;
  };
  const std::array<MoreRowSpec, 3> specs{{
      {"more_hide", IconId::Hide, "Never show this again", "You can bring it back from Settings",
       state.visual_actions_enabled()},
      {"more_settings", IconId::Settings, "Settings", "Sound, pace, your visuals", true},
      {"more_close", IconId::Close, "Close", "Back to the visual", true},
  }};

  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  const float row_pad_x = f.px(16.0F);
  const float row_pad_y = f.px(10.0F);
  const float icon_px = f.px(24.0F);
  const float icon_gap = f.px(14.0F);
  const float text_w = std::max(0.0F, inner_w - 2.0F * row_pad_x - icon_px - icon_gap);
  const float min_density = std::min(f.dp, f.text) * 0.65F;

  struct MeasuredRow {
    float title_density = 1.0F;
    float sub_density = 1.0F;
    float title_h = 0.0F;
    float sub_h = 0.0F;
    float height = 0.0F;
  };
  std::array<MeasuredRow, 3> measured{};
  float rows_total_h = 0.0F;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    MeasuredRow& m = measured[i];
    m.title_density = fit_density(row_title_style, specs[i].title, text_w, f.text, min_density);
    m.sub_density = fit_density(row_sub_style, specs[i].subtitle, text_w, f.text, min_density);
    m.title_h = line_height(row_title_style, m.title_density);
    m.sub_h = line_height(row_sub_style, m.sub_density);
    m.height = std::max(f.px(64.0F), m.title_h + m.sub_h + 2.0F * row_pad_y);
    rows_total_h += m.height;
  }
  rows_total_h += static_cast<float>(specs.size() - 1U) * row_gap;

  const float height = std::min(area.h, 2.0F * pad + header_h + row_gap + rows_total_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};
  add_sheet_chrome(f, sheet, pad, header_h, row_gap, title_style);

  const float item_x = sheet.x + pad;
  const float text_x = item_x + row_pad_x + icon_px + icon_gap;
  const float radius_card = f.px(f.theme.radius_card);
  float y = sheet.y + pad + header_h + row_gap;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    const MoreRowSpec& spec = specs[i];
    const MeasuredRow& m = measured[i];
    const ColorRgba title_fg = spec.enabled ? f.theme.ink : f.theme.ink_secondary;
    WidgetBox row = button_box(std::string(spec.id), std::string(spec.title),
                               {item_x, y, inner_w, m.height}, title_fg, radius_card);
    row.bg_rgba = f.theme.raised;
    f.add(std::move(row));
    f.add(icon_box(std::string(spec.id) + "_icon", spec.icon,
                   {item_x + row_pad_x, y, icon_px, m.height}, title_fg, icon_px));
    const float text_y = y + (m.height - m.title_h - m.sub_h) * 0.5F;
    f.add(text_box(std::string(spec.id) + "_title", spec.title, {text_x, text_y, text_w, m.title_h},
                   title_fg, row_title_style, m.title_density));
    f.add(text_box(std::string(spec.id) + "_subtitle", spec.subtitle,
                   {text_x, text_y + m.title_h, text_w, m.sub_h}, f.theme.ink_secondary,
                   row_sub_style, m.sub_density));
    y += m.height + row_gap;
  }

  rows = {{"close"}, {"more_hide"}, {"more_settings"}, {"more_close"}};
  f.result.initial_focus_id = "more_hide";
  return sheet;
}

Rect layout_library(Frame& f) {
  if (f.form == FormFactor::Tv) {
    return layout_tv_library(f);
  }
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect sheet = sheet_area(f);
  const bool full_screen = covers_visual(state.screen, f.result.viewport);

  const TextStyle title_style = header_style(f);
  const TextStyle name_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const TextStyle author_style = TextStyle::Caption;
  const TextStyle chip_style = TextStyle::Label;
  const bool compact = is_short(f);
  const float pad = f.px(16.0F);
  const float pad_top = compact ? f.px(8.0F) : pad;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float header_gap = f.px(10.0F);
  const float section_gap = f.px(compact ? 8.0F : 12.0F);
  const float grid_top_gap = f.px(compact ? 8.0F : 16.0F);
  const float inner_w = std::max(0.0F, sheet.w - 2.0F * pad);
  const float content_x = sheet.x + pad;

  const bool cache_valid = state.library_cache != nullptr &&
                           state.library_cache->counts.all == state.visuals.size() &&
                           state.library_cache->filter == state.library_filter &&
                           (state.library_filter == LibraryFilter::All ||
                            state.library_cache->filtered_indices.size() ==
                                state.library_cache->counts.count_for(state.library_filter));
  const LibraryCounts counts =
      cache_valid ? state.library_cache->counts : count_library_visuals(state.visuals);
  const std::size_t filtered_count = counts.count_for(state.library_filter);

  // Chip strip metrics.
  const float chip_h = std::max(f.px(48.0F), f.line(chip_style) + f.px(12.0F));
  const float chip_pad_x = f.px(14.0F);
  const float chip_gap = f.px(8.0F);
  std::array<std::string, 5> chip_labels;
  std::array<float, 5> chip_widths{};
  float chips_content_w = 0.0F;
  for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
    const LibraryFilter filter = kLibraryFilters[i];
    chip_labels[i] =
        std::string(library_filter_label(filter)) + " " + std::to_string(counts.count_for(filter));
    const float text_w = std::ceil(measure_text(chip_style, chip_labels[i], f.text));
    chip_widths[i] = std::max(f.px(48.0F), text_w + 2.0F * chip_pad_x);
    chips_content_w += chip_widths[i] + (i > 0U ? chip_gap : 0.0F);
  }
  // A short sheet shows the chips between the title and Close, when enough of them fits there.
  const float title_w = std::ceil(measure_text(title_style, sheet_title(state.screen), f.text));
  const float inline_x = content_x + title_w + header_gap;
  const float inline_w = content_x + inner_w - f.px(48.0F) - header_gap - inline_x;
  const bool inline_chips = compact && inline_w >= f.px(kMinInlineChipsWidthDp);
  const float row_h = std::max(header_h, inline_chips ? chip_h : 0.0F);
  const float header_bottom = sheet.y + pad_top + row_h;
  const float chips_x = inline_chips ? inline_x : content_x;
  const float chips_w = inline_chips ? inline_w : inner_w;
  const float chips_y =
      inline_chips ? sheet.y + pad_top + (row_h - chip_h) * 0.5F : header_bottom + section_gap;
  const bool show_chips = sheet.y + sheet.h >= chips_y + chip_h;
  const Rect chips_rect{chips_x, chips_y, chips_w, show_chips ? chip_h : 0.0F};
  const float chips_max_scroll = show_chips ? std::max(0.0F, chips_content_w - chips_w) : 0.0F;
  const float raw_chip_scroll =
      std::isfinite(state.library_chip_scroll_offset) ? state.library_chip_scroll_offset : 0.0F;
  const float chip_scroll = std::clamp(raw_chip_scroll, 0.0F, chips_max_scroll);

  // 2-column 16:9 card metrics.
  const float col_gap = f.px(12.0F);
  const float row_gap = f.px(compact ? 10.0F : 16.0F);
  const float card_w = std::max(0.0F, (inner_w - col_gap) / static_cast<float>(kGridColumns));
  const float thumb_h = card_w * 9.0F / 16.0F;
  const float text_gap = f.px(6.0F);
  const float name_h = f.line(name_style);
  const float author_h = f.line(author_style);
  const float card_h = thumb_h + text_gap + name_h + author_h;
  const float row_stride = card_h + row_gap;

  const float grid_y =
      show_chips && !inline_chips ? chips_y + chip_h + grid_top_gap : header_bottom + section_gap;
  const float grid_h = std::max(0.0F, sheet.y + sheet.h - grid_y);
  const Rect grid_rect{content_x, grid_y, inner_w, grid_h};

  const std::size_t row_count = (filtered_count + kGridColumns - 1U) / kGridColumns;
  const float content_h =
      row_count > 0U ? static_cast<float>(row_count) * row_stride - row_gap + pad : 0.0F;
  const float max_scroll = std::max(0.0F, content_h - grid_h);
  const float raw_scroll =
      std::isfinite(state.library_scroll_offset) ? state.library_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  // Panel background and header (drawn before scrolled items for contrast checks and z-order).
  if (sheet.h > 0.0F) {
    f.add(fill_box("library_panel", sheet, f.theme.solid,
                   full_screen ? 0.0F : f.px(f.theme.radius_panel)));
    add_sheet_header(f, sheet, pad, pad_top, row_h, header_gap, title_style, "library_header");
  }
  // With the chips between them, the title ends at its text and Close is read after the chips.
  std::optional<WidgetBox> inline_close;
  if (inline_chips && show_chips) {
    inline_close = std::move(f.result.widgets.back());
    f.result.widgets.pop_back();
    WidgetBox& title = f.result.widgets.back();
    title.rect.w = title_w;
    title.available_text_width_px = title_w;
  }

  // Filter chips strip.
  std::vector<std::string> chip_ids;
  if (show_chips) {
    chip_ids.reserve(kLibraryFilters.size());
    float cx = chips_x - chip_scroll;
    for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
      const LibraryFilter filter = kLibraryFilters[i];
      const bool selected = filter == state.library_filter;
      std::string id = library_chip_id(filter);
      const float cw = chip_widths[i];
      WidgetBox chip = button_box(id,
                                  std::string(library_filter_label(filter)) + ", " +
                                      std::to_string(counts.count_for(filter)) + " visuals",
                                  {cx, chips_y, cw, chip_h},
                                  selected ? f.theme.ink_on_light : f.theme.ink, chip_h * 0.5F);
      chip.bg_rgba = selected ? f.theme.ink : f.theme.raised;
      chip.active = selected;
      chip.text_style = chip_style;
      chip.text_density = f.text;
      chip.center_text = true;
      chip.text_width_px = measure_text(chip_style, chip_labels[i], f.text);
      chip.available_text_width_px = std::max(chip.text_width_px, cw - 2.0F * chip_pad_x);
      chip.label = chip_labels[i];
      chip.clip_rect = chips_rect;
      f.add(std::move(chip));
      chip_ids.push_back(std::move(id));
      cx += cw + chip_gap;
    }
  }
  if (inline_close) {
    f.add(std::move(*inline_close));
  }

  // Virtualized 2-column grid: lay out only visible rows plus one row above and below.
  std::vector<std::pair<std::size_t, std::string>> laid_out_cards;
  std::string first_visible_card;
  std::size_t visible_row_offset = 0;
  if (filtered_count > 0U && grid_h > 0.0F && row_stride > 0.0F && card_w > 0.0F) {
    const auto first_visible_row =
        static_cast<std::size_t>(std::max(0.0F, std::floor(scroll / row_stride)));
    const auto last_visible_row =
        static_cast<std::size_t>(std::max(0.0F, std::floor((scroll + grid_h) / row_stride)));
    const std::size_t first_row = first_visible_row > 0U ? first_visible_row - 1U : 0U;
    const std::size_t end_row = std::min(row_count, last_visible_row + 2U);
    const std::size_t first_idx = first_row * kGridColumns;
    const std::size_t end_idx = std::min(filtered_count, end_row * kGridColumns);
    const std::size_t visible_idx = first_visible_row * kGridColumns;
    if (visible_idx < filtered_count) {
      first_visible_card = library_card_id(visible_idx);
    }

    const float radius_card = f.px(f.theme.radius_card);
    const float border_w = f.px(3.0F);
    const float badge_inset = f.px(6.0F);
    const float heart_side = f.px(28.0F);
    const float heart_icon = f.px(16.0F);
    const float flash_h = std::max(f.px(22.0F), f.line(TextStyle::Caption) + f.px(4.0F));
    const float flash_pad_x = f.px(8.0F);
    const float placeholder_pad_x = f.px(10.0F);

    const auto emit_card = [&](std::size_t filtered_idx, const VisualItem& item) {
      const std::size_t row = filtered_idx / kGridColumns;
      const std::size_t col = filtered_idx % kGridColumns;
      const float card_x = content_x + static_cast<float>(col) * (card_w + col_gap);
      const float card_y = grid_y + static_cast<float>(row) * row_stride - scroll;
      const bool current = !state.visual_id.empty() && item.id == state.visual_id;
      const bool show_flashes = state.skip_flashing && item.flashing;
      std::string id = library_card_id(filtered_idx);

      // Interactive card target (covers thumbnail + title + author).
      WidgetBox card = button_box(id, card_accessible_label(item, current, show_flashes),
                                  {card_x, card_y, card_w, card_h}, f.theme.ink, radius_card);
      card.active = current;
      card.clip_rect = grid_rect;
      f.add(std::move(card));

      const Rect thumb_rect{card_x, card_y, card_w, thumb_h};

      // Placeholder fill and centered title (covered completely when the thumbnail image loads).
      WidgetBox thumb_bg = fill_box("library_thumb_bg_" + std::to_string(filtered_idx), thumb_rect,
                                    f.theme.raised, radius_card);
      thumb_bg.passive = true;
      thumb_bg.clip_rect = grid_rect;
      f.add(std::move(thumb_bg));

      WidgetBox placeholder =
          text_box("library_thumb_name_" + std::to_string(filtered_idx), item.title,
                   {thumb_rect.x + placeholder_pad_x, thumb_rect.y,
                    std::max(0.0F, thumb_rect.w - 2.0F * placeholder_pad_x), thumb_rect.h},
                   f.theme.ink, TextStyle::Caption, f.text, true);
      placeholder.clip_rect = grid_rect;
      f.add(std::move(placeholder));

      // Thumbnail image (transparent placeholder when missing so the name above remains visible)
      // and optional 3 dp orange outline on the playing visual.
      if (!item.thumbnail.empty() || current) {
        WidgetBox thumb = fill_box("library_thumb_" + std::to_string(filtered_idx), thumb_rect,
                                   {0, 0, 0, 0}, radius_card);
        thumb.image_key = item.thumbnail;
        if (current) {
          thumb.border_rgba = f.theme.accent;
          thumb.border_width = border_w;
        }
        thumb.passive = true;
        thumb.clip_rect = grid_rect;
        f.add(std::move(thumb));
      }

      // Optional Flashes badge (top-left, on `pane`).
      if (show_flashes) {
        constexpr std::string_view kFlashes = "Flashes";
        const float max_pill_w = std::max(0.0F, thumb_rect.w - 2.0F * badge_inset -
                                                    (item.liked ? heart_side + f.px(4.0F) : 0.0F));
        const float max_text_w = std::max(0.0F, max_pill_w - 2.0F * flash_pad_x);
        const float flash_density =
            fit_density(TextStyle::Caption, kFlashes, max_text_w, f.text, std::min(f.dp, f.text));
        const float text_w = std::ceil(measure_text(TextStyle::Caption, kFlashes, flash_density));
        const float pill_w = std::min(max_pill_w, text_w + 2.0F * flash_pad_x);
        if (pill_w > 0.0F) {
          WidgetBox badge =
              text_box("library_flashes_" + std::to_string(filtered_idx), kFlashes,
                       {thumb_rect.x + badge_inset, thumb_rect.y + badge_inset, pill_w, flash_h},
                       f.theme.ink, TextStyle::Caption, flash_density, true);
          badge.available_text_width_px =
              std::max(badge.text_width_px, pill_w - 2.0F * flash_pad_x);
          badge.bg_rgba = f.theme.pane;
          badge.corner_radius = std::min(flash_h * 0.5F, f.px(10.0F));
          badge.clip_rect = grid_rect;
          f.add(std::move(badge));
        }
      }

      // Optional Heart badge (top-right, on `pane`).
      if (item.liked) {
        const Rect badge_rect{thumb_rect.x + thumb_rect.w - badge_inset - heart_side,
                              thumb_rect.y + badge_inset, heart_side, heart_side};
        WidgetBox badge = icon_box("library_heart_" + std::to_string(filtered_idx),
                                   IconId::HeartFilled, badge_rect, f.theme.ink, heart_icon);
        badge.bg_rgba = f.theme.pane;
        badge.corner_radius = heart_side * 0.5F;
        badge.clip_rect = grid_rect;
        f.add(std::move(badge));
      }

      // Name and author below the thumbnail.
      const float name_y = thumb_rect.y + thumb_rect.h + text_gap;
      WidgetBox name = text_box("library_name_" + std::to_string(filtered_idx), item.title,
                                {card_x, name_y, card_w, name_h}, f.theme.ink, name_style, f.text);
      name.clip_rect = grid_rect;
      f.add(std::move(name));

      if (!item.author.empty()) {
        WidgetBox author = text_box("library_author_" + std::to_string(filtered_idx), item.author,
                                    {card_x, name_y + name_h, card_w, author_h},
                                    f.theme.ink_secondary, author_style, f.text);
        author.clip_rect = grid_rect;
        f.add(std::move(author));
      }

      laid_out_cards.emplace_back(filtered_idx, std::move(id));
    };

    laid_out_cards.reserve(end_idx - first_idx);
    if (state.library_filter == LibraryFilter::All) {
      for (std::size_t i = first_idx; i < end_idx; ++i) {
        emit_card(i, state.visuals[i]);
      }
    } else if (cache_valid) {
      const std::vector<std::size_t>& indices = state.library_cache->filtered_indices;
      for (std::size_t i = first_idx; i < end_idx; ++i) {
        emit_card(i, state.visuals[indices[i]]);
      }
    } else {
      std::size_t match = 0;
      for (const VisualItem& item : state.visuals) {
        if (!matches_library_filter(item, state.library_filter)) {
          continue;
        }
        if (match >= end_idx) {
          break;
        }
        if (match >= first_idx) {
          emit_card(match, item);
        }
        ++match;
      }
    }
    if (visible_idx >= first_idx && (visible_idx - first_idx) < laid_out_cards.size()) {
      visible_row_offset = visible_idx - first_idx;
    }
  } else if (filtered_count == 0U && grid_h > 0.0F) {
    const std::string_view message = empty_library_text(state.library_filter, tv);
    const float max_text_w = std::max(0.0F, inner_w - 2.0F * pad);
    const std::vector<std::string> lines = wrap_text(TextStyle::Body, message, max_text_w, f.text);
    const float line_h = f.line(TextStyle::Body);
    const float total_h = static_cast<float>(lines.size()) * line_h;
    float ly = grid_y + std::max(0.0F, (grid_h - total_h) * 0.5F);
    for (std::size_t i = 0; i < lines.size(); ++i) {
      WidgetBox line = text_box(i == 0U ? "library_empty" : "library_empty_" + std::to_string(i),
                                lines[i], {content_x + pad, ly, max_text_w, line_h},
                                f.theme.ink_secondary, TextStyle::Body, f.text, true);
      line.clip_rect = grid_rect;
      f.add(std::move(line));
      ly += line_h;
    }
  }

  f.result.library_scroll = LibraryScrollInfo{
      .open = true,
      .panel_rect = sheet,
      .grid_rect = grid_rect,
      .chips_rect = chips_rect,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .row_height = card_h,
      .row_stride = row_stride,
      .chips_content_width = chips_content_w,
      .chips_scroll_offset = chip_scroll,
      .chips_max_scroll = chips_max_scroll,
      .filtered_count = filtered_count,
      .laid_out_cards = laid_out_cards.size(),
  };

  // Focus links: close -> chips -> first visible 2-column row of cards.
  std::vector<FocusLink>& links = f.result.focus_links;
  const std::string first_chip = chip_ids.empty() ? "" : library_chip_id(state.library_filter);
  const std::string first_card = laid_out_cards.empty() ? "" : laid_out_cards.front().second;
  const std::string chip_down_fallback =
      !first_visible_card.empty() ? first_visible_card : first_card;

  // Chips in the header row form one ring with Close.
  const bool chips_beside_close = inline_close.has_value();
  if (chips_beside_close) {
    links.push_back(FocusLink{.from = "close",
                              .down = chip_down_fallback,
                              .left = chip_ids.back(),
                              .right = chip_ids.front()});
  } else {
    links.push_back(
        FocusLink{.from = "close", .down = !first_chip.empty() ? first_chip : chip_down_fallback});
  }

  const auto card_center_x = [&](std::size_t col) {
    return content_x + static_cast<float>(col) * (card_w + col_gap) + card_w * 0.5F;
  };
  const auto chip_center_x = [&](std::size_t i) {
    float cx = chips_x - chip_scroll;
    for (std::size_t j = 0; j < i; ++j) {
      cx += chip_widths[j] + chip_gap;
    }
    return cx + chip_widths[i] * 0.5F;
  };
  const auto nearest_chip = [&](float x) -> std::string {
    if (chip_ids.empty()) {
      return "close";
    }
    std::size_t best = 0;
    float best_dist = std::abs(chip_center_x(0) - x);
    for (std::size_t i = 1; i < chip_ids.size(); ++i) {
      const float dist = std::abs(chip_center_x(i) - x);
      if (dist < best_dist) {
        best_dist = dist;
        best = i;
      }
    }
    return chip_ids[best];
  };

  for (std::size_t i = 0; i < chip_ids.size(); ++i) {
    std::string down = chip_down_fallback;
    if (visible_row_offset + 1U < laid_out_cards.size()) {
      const float cx = chip_center_x(i);
      down = std::abs(card_center_x(0) - cx) <= std::abs(card_center_x(1) - cx)
                 ? laid_out_cards[visible_row_offset].second
                 : laid_out_cards[visible_row_offset + 1U].second;
    } else if (visible_row_offset < laid_out_cards.size()) {
      down = laid_out_cards[visible_row_offset].second;
    }
    links.push_back(FocusLink{
        .from = chip_ids[i],
        .up = chips_beside_close ? "" : "close",
        .down = std::move(down),
        .left = chips_beside_close && i == 0U
                    ? "close"
                    : chip_ids[(i + chip_ids.size() - 1U) % chip_ids.size()],
        .right = chips_beside_close && i + 1U == chip_ids.size()
                     ? "close"
                     : chip_ids[(i + 1U) % chip_ids.size()],
    });
  }

  for (std::size_t i = 0; i < laid_out_cards.size(); ++i) {
    const std::size_t idx = laid_out_cards[i].first;
    const std::size_t col = idx % kGridColumns;
    FocusLink link{.from = laid_out_cards[i].second};
    if (i < kGridColumns) {
      link.up = nearest_chip(card_center_x(col));
    } else {
      link.up = laid_out_cards[i - kGridColumns].second;
    }
    if (i + kGridColumns < laid_out_cards.size()) {
      link.down = laid_out_cards[i + kGridColumns].second;
    } else if (col == 1U && i + 1U < laid_out_cards.size()) {
      link.down = laid_out_cards[i + 1U].second;
    }
    if (col == 0U && i + 1U < laid_out_cards.size() && laid_out_cards[i + 1U].first == idx + 1U) {
      link.right = laid_out_cards[i + 1U].second;
    } else if (col == 1U && i > 0U && laid_out_cards[i - 1U].first + 1U == idx) {
      link.left = laid_out_cards[i - 1U].second;
    }
    links.push_back(std::move(link));
  }

  f.result.initial_focus_id = !first_visible_card.empty() ? first_visible_card
                              : !first_card.empty()       ? first_card
                              : !first_chip.empty()       ? first_chip
                                                          : "close";
  return sheet;
}

std::string_view pool_label(core::PlaybackPool pool) {
  switch (pool) {
  case core::PlaybackPool::Everything:
    return "Everything";
  case core::PlaybackPool::Liked:
    return "Liked";
  case core::PlaybackPool::Calm:
    return "Calm";
  case core::PlaybackPool::Flow:
    return "Flow";
  case core::PlaybackPool::Wild:
    return "Wild";
  }
  return "Everything";
}

std::string listening_to_subtitle(const UiState& state, bool pointer) {
  if (state.audio_permission_missing) {
    return "No microphone access";
  }
  std::string chosen;
  if (state.demo_mode) {
    chosen = "Demo beat";
  } else if (state.audio_source == core::AudioInput::Microphone) {
    chosen = "Microphone";
  } else if (pointer) {
    chosen = "System default";
    if (!state.output_device.empty()) {
      for (const AudioDeviceOption& opt : state.audio_output_devices) {
        if (opt.id == state.output_device) {
          chosen = opt.label;
          break;
        }
      }
    }
  } else {
    chosen = "This device";
  }
  const std::string_view active = sound_source_name(state.audio_source_label);
  if (active == "no sound") {
    return chosen;
  }
  if (state.demo_mode) {
    if (active != "demo beat") {
      return chosen + " (using " + std::string(active) + ")";
    }
  } else if (state.audio_source == core::AudioInput::Microphone) {
    if (active != "microphone") {
      return chosen + " (using " + std::string(active) + ")";
    }
  } else {
    if (active == "microphone" || active == "demo beat" || active == "audio file") {
      return chosen + " (using " + std::string(active) + ")";
    }
    if (!state.audio_status_banner.empty()) {
      return chosen + " (" + state.audio_status_banner + ")";
    }
  }
  return chosen;
}

std::string pace_label(int seconds) {
  if (seconds >= 60 && seconds % 60 == 0) {
    return std::to_string(seconds / 60) + " min";
  }
  return countdown_text(seconds);
}

std::string hidden_visuals_subtitle(std::size_t count) {
  if (count == 0U) {
    return "None hidden";
  }
  return std::to_string(count) + " hidden";
}

Rect layout_settings(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect sheet = sheet_area(f);
  const bool full_screen = covers_visual(state.screen, f.result.viewport);
  const TextStyle title_style = header_style(f);
  const TextStyle section_style = tv ? TextStyle::TvRowTitle : TextStyle::Section;
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;

  const bool compact = is_short(f);
  const float pad = f.px(f.width_dp < 380.0F ? 14.0F : 16.0F);
  const float pad_top = compact ? f.px(8.0F) : pad;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float header_gap = f.px(compact ? 4.0F : 8.0F);
  const float inner_w = std::max(0.0F, sheet.w - 2.0F * pad);
  const float content_x = sheet.x + pad;
  const float content_y = sheet.y + pad_top + header_h + header_gap;
  const float content_h = std::max(0.0F, sheet.y + sheet.h - content_y);
  const Rect content_rect{sheet.x, content_y, sheet.w, content_h};

  const float min_d = std::min(f.dp, f.text) * 0.72F;
  const float row_title_lh = f.line(row_title_style);
  const float row_sub_lh = f.line(row_sub_style);
  const float section_lh = f.line(section_style);
  const float section_top_gap = f.px(20.0F);
  const float first_section_top_gap = f.px(6.0F);
  const float section_bottom_gap = f.px(8.0F);
  const float row_pad_y = f.px(compact ? 4.0F : 10.0F);
  const float divider_h = std::max(1.0F, f.px(1.0F));
  const float btn_h = std::max(f.px(48.0F), f.line(btn_style) + f.px(14.0F));
  const float btn_pad_x = f.px(16.0F);
  const float control_gap = f.px(12.0F);
  const float switch_w = f.px(52.0F);
  const float switch_h = f.px(30.0F);
  const float switch_knob = f.px(24.0F);
  const float slider_track_h = f.px(6.0F);
  const float slider_knob_d = f.px(20.0F);
  const float slider_hit_h = f.px(48.0F);

  const std::string listening_sub = listening_to_subtitle(state, f.pointer());
  const std::string listening_btn = state.audio_permission_missing ? "Allow" : "Change";
  const std::string mood_sub =
      std::string(pool_label(state.pool)) + ", every " + pace_label(state.interval_seconds);
  const std::string style_sub =
      state.style == core::VisualStyle::Spectrum ? "Spectrum bars" : "MilkDrop";
  const std::string hidden_sub = hidden_visuals_subtitle(state.hidden_count);
  const std::string perf_sub = format_performance_line(state);
  const int bass_pct = std::clamp(state.bass_reaction_percent, core::kMinBassReactionPercent,
                                  core::kMaxBassReactionPercent);
  const std::string bass_value = std::to_string(bass_pct) + "%";

  enum class ItemKind : std::uint8_t {
    Section,
    ButtonRow,
    SwitchRow,
    BassSlider,
    Divider,
  };
  struct Item {
    ItemKind kind = ItemKind::Divider;
    std::string_view id{};
    std::string_view title{};
    std::string subtitle{};
    std::string_view button_label{};
    bool toggled = false;
    bool accent_button = false;
    bool enabled = true;
    float height = 0.0F;
    float button_w = 0.0F;
    float btn_density = 1.0F;
    float label_density = 1.0F;
    float sub_density = 1.0F;
    // The subtitle wraps to two lines at most, so larger text is never cut mid-sentence.
    std::vector<std::string> sub_lines{};
  };

  const auto wrap_subtitle = [&](std::string_view text, float width) {
    std::vector<std::string> lines = wrap_lines(row_sub_style, text, width, f.text);
    if (lines.size() > 2U) {
      std::string rest = lines[1];
      for (std::size_t i = 2; i < lines.size(); ++i) {
        rest += " " + lines[i];
      }
      lines.resize(2);
      lines[1] = std::move(rest);
    }
    for (std::string& line : lines) {
      line = ellipsize(row_sub_style, line, width, f.text);
    }
    return lines;
  };

  std::vector<Item> items;
  items.reserve(16);
  const auto push_divider = [&]() {
    items.push_back(Item{.kind = ItemKind::Divider, .height = divider_h});
  };
  const auto push_section = [&](std::string_view id, std::string_view title, bool first) {
    if (compact) { // Rows matter more than headers here: only a divider between sections.
      if (!first) {
        push_divider();
      }
      return;
    }
    Item item{.kind = ItemKind::Section, .id = id, .title = title};
    item.label_density = fit_density(section_style, title, inner_w, f.text, min_d);
    item.height = (first ? first_section_top_gap : section_top_gap) +
                  line_height(section_style, item.label_density) + section_bottom_gap;
    items.push_back(std::move(item));
  };
  const auto push_button_row = [&](std::string_view id, std::string_view title, std::string sub,
                                   std::string_view btn, bool accent, bool enabled) {
    Item item{.kind = ItemKind::ButtonRow,
              .id = id,
              .title = title,
              .subtitle = std::move(sub),
              .button_label = btn,
              .accent_button = accent,
              .enabled = enabled};
    const float max_btn_w = std::min(inner_w * 0.48F, f.px(160.0F));
    item.btn_density =
        fit_density(btn_style, btn, std::max(0.0F, max_btn_w - 2.0F * btn_pad_x), f.text, min_d);
    const float natural_btn_w =
        std::ceil(measure_text(btn_style, btn, item.btn_density)) + 2.0F * btn_pad_x;
    item.button_w = std::clamp(natural_btn_w, f.px(48.0F), std::max(f.px(48.0F), max_btn_w));
    const float text_w = std::max(0.0F, inner_w - item.button_w - control_gap);
    item.label_density = fit_density(row_title_style, title, text_w, f.text, min_d);
    item.sub_density = f.text;
    item.sub_lines = wrap_subtitle(item.subtitle, text_w);
    const float text_h = line_height(row_title_style, item.label_density) +
                         static_cast<float>(item.sub_lines.size()) * row_sub_lh;
    item.height = std::max({f.px(56.0F), btn_h + 2.0F * row_pad_y, text_h + 2.0F * row_pad_y});
    items.push_back(std::move(item));
  };
  const auto push_switch_row = [&](std::string_view id, std::string_view title, std::string sub,
                                   bool on, bool fit_subtitle = false) {
    Item item{.kind = ItemKind::SwitchRow,
              .id = id,
              .title = title,
              .subtitle = std::move(sub),
              .toggled = on};
    const float text_w = std::max(0.0F, inner_w - switch_w - control_gap);
    item.label_density = fit_density(row_title_style, title, text_w, f.text, min_d);
    if (fit_subtitle) { // A live readout: one line, shrunk to fit.
      item.sub_density = !item.subtitle.empty()
                             ? fit_density(row_sub_style, item.subtitle, text_w, f.text, min_d)
                             : f.text;
      if (!item.subtitle.empty()) {
        item.sub_lines = {item.subtitle};
      }
    } else {
      item.sub_density = f.text;
      item.sub_lines = wrap_subtitle(item.subtitle, text_w);
    }
    const float text_h =
        line_height(row_title_style, item.label_density) +
        static_cast<float>(item.sub_lines.size()) * line_height(row_sub_style, item.sub_density);
    item.height = std::max({f.px(56.0F), switch_h + 2.0F * row_pad_y, text_h + 2.0F * row_pad_y});
    items.push_back(std::move(item));
  };
  const auto push_bass_slider = [&]() {
    Item item{.kind = ItemKind::BassSlider,
              .id = "settings_bass_slider",
              .title = "Reaction to bass",
              .subtitle = bass_value};
    const float val_w = std::ceil(measure_text(row_sub_style, bass_value, f.text));
    const float title_w = std::max(0.0F, inner_w - val_w - control_gap);
    item.label_density = fit_density(row_title_style, item.title, title_w, f.text, min_d);
    const float top_h = std::max(line_height(row_title_style, item.label_density), row_sub_lh);
    item.height = row_pad_y + top_h + slider_hit_h;
    items.push_back(std::move(item));
  };

  push_section("settings_section_sound", "Sound", true);
  push_button_row("settings_listening", "Listening to", listening_sub, listening_btn,
                  state.audio_permission_missing, true);
  push_divider();
  push_bass_slider();

  push_section("settings_section_playback", "Playback", false);
  push_button_row("settings_mood", "What plays next", mood_sub, "Change", false, true);
  push_divider();
  push_switch_row("settings_skip_flashing", "Skip flashing visuals",
                  "Leaves out most fast, strobing ones", state.skip_flashing);
  push_divider();
  push_switch_row("settings_keep_clean", "Keep the screen clean",
                  "No messages while controls are hidden", state.keep_screen_clean);
  push_divider();
  push_button_row("settings_style", "Style", style_sub, "Change", false, state.can_switch_style);

  push_section("settings_section_visuals", "Your visuals", false);
  push_button_row("settings_add_visuals", "Add visuals", ".milk files or a .zip", "Add", false,
                  true);
  push_divider();
  push_button_row("settings_export_liked", "Export liked", "One .zip", "Export", false,
                  state.liked_count > 0U);
  push_divider();
  push_button_row("settings_restore_hidden", "Hidden visuals", hidden_sub, "Restore all", false,
                  state.hidden_count > 0U);

  push_section("settings_section_advanced", "Advanced", false);
  push_switch_row("settings_performance", "Performance readout", perf_sub, state.show_performance,
                  true);

  float total_h = pad;
  for (const Item& item : items) {
    total_h += item.height;
  }
  const float max_scroll = std::max(0.0F, total_h - content_h);
  const float raw_scroll =
      std::isfinite(state.settings_scroll_offset) ? state.settings_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  if (sheet.h > 0.0F) {
    f.add(fill_box("settings_panel", sheet, f.theme.solid,
                   full_screen ? 0.0F : f.px(f.theme.radius_panel)));
    add_sheet_header(f, sheet, pad, pad_top, header_h, f.px(10.0F), title_style, "sheet_header");
  }

  rows.push_back({"close"});
  Rect bass_slider_rect{};
  float y = content_y - scroll;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const Item& item = items[i];
    if (item.kind == ItemKind::Divider) {
      WidgetBox div = fill_box("settings_divider_" + std::to_string(i),
                               {content_x, y, inner_w, item.height}, f.theme.line, 0.0F);
      div.passive = true;
      div.clip_rect = content_rect;
      f.add(std::move(div));
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::Section) {
      const float top_gap = (i == 0U) ? first_section_top_gap : section_top_gap;
      const float text_h = line_height(section_style, item.label_density);
      WidgetBox hdr =
          text_box(std::string(item.id), item.title, {content_x, y + top_gap, inner_w, text_h},
                   f.theme.ink, section_style, item.label_density);
      hdr.clip_rect = content_rect;
      f.add(std::move(hdr));
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::ButtonRow) {
      const float text_w = std::max(0.0F, inner_w - item.button_w - control_gap);
      const float title_h = line_height(row_title_style, item.label_density);
      const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * row_sub_lh;
      const float text_y = y + (item.height - text_h) * 0.5F;
      WidgetBox title = text_box(std::string(item.id) + "_title", item.title,
                                 {content_x, text_y, text_w, title_h}, f.theme.ink, row_title_style,
                                 item.label_density);
      title.clip_rect = content_rect;
      f.add(std::move(title));
      add_subtitle_lines(f, item.id, item.sub_lines, content_x, text_y + title_h, text_w,
                         row_sub_lh, row_sub_style, item.sub_density, content_rect);

      const Rect btn_rect{content_x + inner_w - item.button_w, y + (item.height - btn_h) * 0.5F,
                          item.button_w, btn_h};
      const ColorRgba bg = item.accent_button ? f.theme.accent : f.theme.raised;
      const ColorRgba fg = item.accent_button ? f.theme.ink_on_accent
                           : item.enabled     ? f.theme.ink
                                              : f.theme.ink_secondary;
      WidgetBox btn = text_box(std::string(item.id), item.button_label, btn_rect, fg, btn_style,
                               item.btn_density, true);
      btn.accessible_label = std::string(item.title);
      if (!item.subtitle.empty()) {
        btn.accessible_label += ", " + std::string(item.subtitle);
      }
      btn.accessible_label += ", " + std::string(item.button_label);
      btn.bg_rgba = bg;
      btn.corner_radius = btn_h * 0.5F;
      btn.passive = false;
      btn.focusable = true;
      btn.touch_target = true;
      btn.clip_rect = content_rect;
      f.add(std::move(btn));
      rows.push_back({std::string(item.id)});
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::SwitchRow) {
      const float text_w = std::max(0.0F, inner_w - switch_w - control_gap);
      const float title_h = line_height(row_title_style, item.label_density);
      const float sub_h = line_height(row_sub_style, item.sub_density);
      const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * sub_h;
      const float text_y = y + (item.height - text_h) * 0.5F;
      WidgetBox target = button_box(
          std::string(item.id), std::string(item.title) + (item.toggled ? ", on" : ", off"),
          {content_x, y, inner_w, item.height}, f.theme.ink, f.px(f.theme.radius_card));
      if (!item.subtitle.empty()) {
        target.accessible_label += ", " + std::string(item.subtitle);
      }
      target.active = item.toggled;
      target.clip_rect = content_rect;
      f.add(std::move(target));

      WidgetBox title = text_box(std::string(item.id) + "_title", item.title,
                                 {content_x, text_y, text_w, title_h}, f.theme.ink, row_title_style,
                                 item.label_density);
      title.clip_rect = content_rect;
      f.add(std::move(title));
      add_subtitle_lines(f, item.id, item.sub_lines, content_x, text_y + title_h, text_w, sub_h,
                         row_sub_style, item.sub_density, content_rect);

      const float track_x = content_x + inner_w - switch_w;
      const float track_y = y + (item.height - switch_h) * 0.5F;
      WidgetBox track =
          fill_box(std::string(item.id) + "_track", {track_x, track_y, switch_w, switch_h},
                   item.toggled ? f.theme.accent : f.theme.raised, switch_h * 0.5F);
      track.passive = true;
      track.clip_rect = content_rect;
      f.add(std::move(track));
      const float knob_pad = (switch_h - switch_knob) * 0.5F;
      const float knob_x =
          item.toggled ? track_x + switch_w - knob_pad - switch_knob : track_x + knob_pad;
      WidgetBox knob = fill_box(std::string(item.id) + "_knob",
                                {knob_x, track_y + knob_pad, switch_knob, switch_knob}, f.theme.ink,
                                switch_knob * 0.5F);
      knob.passive = true;
      knob.clip_rect = content_rect;
      f.add(std::move(knob));
      rows.push_back({std::string(item.id)});
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::BassSlider) {
      const float val_w = std::ceil(measure_text(row_sub_style, item.subtitle, f.text));
      const float title_w = std::max(0.0F, inner_w - val_w - control_gap);
      const float title_h = line_height(row_title_style, item.label_density);
      const float top_h = std::max(title_h, row_sub_lh);
      WidgetBox title =
          text_box("settings_bass_title", item.title, {content_x, y + row_pad_y, title_w, top_h},
                   f.theme.ink, row_title_style, item.label_density);
      title.clip_rect = content_rect;
      f.add(std::move(title));
      WidgetBox val = text_box("settings_bass_value", item.subtitle,
                               {content_x + inner_w - val_w, y + row_pad_y, val_w, top_h},
                               f.theme.ink_secondary, row_sub_style, f.text, true);
      val.clip_rect = content_rect;
      f.add(std::move(val));

      bass_slider_rect = {content_x, y + row_pad_y + top_h, inner_w, slider_hit_h};
      WidgetBox slider = button_box("settings_bass_slider",
                                    "Reaction to bass, " + std::to_string(bass_pct) + " percent",
                                    bass_slider_rect, f.theme.ink, f.px(f.theme.radius_card));
      slider.clip_rect = content_rect;
      f.add(std::move(slider));

      const float frac =
          static_cast<float>(bass_pct - core::kMinBassReactionPercent) /
          static_cast<float>(core::kMaxBassReactionPercent - core::kMinBassReactionPercent);
      const float track_pad_x = slider_knob_d * 0.5F;
      const float track_x = bass_slider_rect.x + track_pad_x;
      const float track_w = std::max(0.0F, bass_slider_rect.w - 2.0F * track_pad_x);
      const float track_y = bass_slider_rect.y + (bass_slider_rect.h - slider_track_h) * 0.5F;
      WidgetBox track = fill_box("settings_bass_track", {track_x, track_y, track_w, slider_track_h},
                                 f.theme.raised, slider_track_h * 0.5F);
      track.passive = true;
      track.clip_rect = content_rect;
      f.add(std::move(track));
      const float fill_w = std::clamp(frac, 0.0F, 1.0F) * track_w;
      if (fill_w > 0.0F) {
        WidgetBox fill = fill_box("settings_bass_fill", {track_x, track_y, fill_w, slider_track_h},
                                  f.theme.accent, slider_track_h * 0.5F);
        fill.passive = true;
        fill.clip_rect = content_rect;
        f.add(std::move(fill));
      }
      const float knob_x = track_x + fill_w - slider_knob_d * 0.5F;
      const float knob_y = bass_slider_rect.y + (bass_slider_rect.h - slider_knob_d) * 0.5F;
      WidgetBox knob =
          fill_box("settings_bass_knob", {knob_x, knob_y, slider_knob_d, slider_knob_d},
                   f.theme.ink, slider_knob_d * 0.5F);
      knob.passive = true;
      knob.clip_rect = content_rect;
      f.add(std::move(knob));
      rows.push_back({"settings_bass_slider"});
      y += item.height;
    }
  }

  f.result.settings_scroll = SettingsScrollInfo{
      .open = true,
      .panel_rect = sheet,
      .content_rect = content_rect,
      .bass_slider_rect = bass_slider_rect,
      .content_height = total_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = row_title_lh + row_sub_lh + 2.0F * row_pad_y,
  };
  f.result.initial_focus_id = "settings_listening";
  (void)section_lh;
  return sheet;
}

Rect layout_sound_source(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const bool pointer = f.pointer();
  const Rect area = sheet_area(f);
  const float pad = f.px(16.0F);
  const float row_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  const float row_pad_x = f.px(16.0F);
  const float row_pad_y = f.px(10.0F);
  const float text_w = std::max(0.0F, inner_w - 2.0F * row_pad_x);
  const float min_d = std::min(f.dp, f.text) * 0.72F;

  struct Option {
    std::string id;
    std::string title;
    std::string subtitle;
    bool selected = false;
  };
  std::vector<Option> options;
  if (pointer) {
    options.push_back({
        .id = "sound_device_0",
        .title = "System default",
        .subtitle = "Current output device",
        .selected = !state.demo_mode && state.audio_source == core::AudioInput::Device &&
                    state.output_device.empty(),
    });
    for (std::size_t i = 0; i < state.audio_output_devices.size(); ++i) {
      const AudioDeviceOption& dev = state.audio_output_devices[i];
      options.push_back({
          .id = "sound_device_" + std::to_string(i + 1U),
          .title = dev.label,
          .subtitle = "Output device",
          .selected = !state.demo_mode && state.audio_source == core::AudioInput::Device &&
                      state.output_device == dev.id,
      });
    }
  } else {
    options.push_back({
        .id = "sound_device_0",
        .title = "This device",
        .subtitle = "Whatever is playing on this device",
        .selected = !state.demo_mode && state.audio_source == core::AudioInput::Device,
    });
  }
  if (!pointer) {
    options.push_back({
        .id = "sound_microphone",
        .title = "Microphone",
        .subtitle = "Listens through the mic",
        .selected = !state.demo_mode && state.audio_source == core::AudioInput::Microphone,
    });
  }
  options.push_back({
      .id = "sound_demo_beat",
      .title = "Demo beat",
      .subtitle = "Built-in 120 BPM test beat",
      .selected = state.demo_mode,
  });

  struct Measured {
    float title_d = 1.0F;
    float sub_d = 1.0F;
    float title_h = 0.0F;
    float sub_h = 0.0F;
    float height = 0.0F;
  };
  std::vector<Measured> measured(options.size());
  float rows_h = 0.0F;
  for (std::size_t i = 0; i < options.size(); ++i) {
    Measured& m = measured[i];
    m.title_d = fit_density(row_title_style, options[i].title, text_w, f.text, min_d);
    m.sub_d = fit_density(row_sub_style, options[i].subtitle, text_w, f.text, min_d);
    m.title_h = line_height(row_title_style, m.title_d);
    m.sub_h = line_height(row_sub_style, m.sub_d);
    m.height = std::max(f.px(60.0F), m.title_h + m.sub_h + 2.0F * row_pad_y);
    rows_h += m.height + (i > 0U ? row_gap : 0.0F);
  }

  const float height = std::min(area.h, 2.0F * pad + header_h + row_gap + rows_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};
  const Rect list_clip{sheet.x, sheet.y + pad + header_h + row_gap, sheet.w,
                       std::max(0.0F, sheet.h - (2.0F * pad + header_h + row_gap))};
  add_sheet_chrome(f, sheet, pad, header_h, row_gap, title_style);

  const float item_x = sheet.x + pad;
  const float text_x = item_x + row_pad_x;
  const float radius_card = f.px(f.theme.radius_card);
  float y = sheet.y + pad + header_h + row_gap;
  rows.push_back({"close"});
  for (std::size_t i = 0; i < options.size(); ++i) {
    const Option& opt = options[i];
    const Measured& m = measured[i];
    const ColorRgba bg = opt.selected ? f.theme.ink : f.theme.raised;
    const ColorRgba title_fg = opt.selected ? f.theme.ink_on_light : f.theme.ink;
    const ColorRgba sub_fg = opt.selected ? f.theme.ink_on_light : f.theme.ink_secondary;
    WidgetBox row =
        button_box(opt.id, opt.title, {item_x, y, inner_w, m.height}, title_fg, radius_card);
    row.bg_rgba = bg;
    row.active = opt.selected;
    row.clip_rect = list_clip;
    f.add(std::move(row));
    const float text_y = y + (m.height - m.title_h - m.sub_h) * 0.5F;
    WidgetBox title = text_box(opt.id + "_title", opt.title, {text_x, text_y, text_w, m.title_h},
                               title_fg, row_title_style, m.title_d);
    title.clip_rect = list_clip;
    f.add(std::move(title));
    WidgetBox sub =
        text_box(opt.id + "_subtitle", opt.subtitle, {text_x, text_y + m.title_h, text_w, m.sub_h},
                 sub_fg, row_sub_style, m.sub_d);
    sub.clip_rect = list_clip;
    f.add(std::move(sub));
    rows.push_back({opt.id});
    y += m.height + row_gap;
  }

  f.result.initial_focus_id = "sound_device_0";
  return sheet;
}

} // namespace

// The library, mood, more, settings, sound-source, first-run, and no-sound sheets; About has no
// content yet.
Rect layout_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  if (state.screen == UiScreen::Library) {
    return layout_library(f);
  }
  if (state.screen == UiScreen::Mood) {
    return layout_mood_sheet(f, rows);
  }
  if (state.screen == UiScreen::More) {
    return layout_more_sheet(f, rows);
  }
  if (state.screen == UiScreen::Settings) {
    return layout_settings(f, rows);
  }
  if (state.screen == UiScreen::SoundSource) {
    return layout_sound_source(f, rows);
  }
  if (state.screen == UiScreen::FirstRun) {
    return layout_first_run(f);
  }
  if (state.screen == UiScreen::NoSound) {
    return layout_no_sound(f);
  }
  const Rect area = sheet_area(f);
  const TextStyle title_style = header_style(f);
  const float pad = f.px(16.0F);
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float fitted = 2.0F * pad + header_h;
  const float height = std::min(area.h, fitted);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};

  if (height > 0.0F) {
    add_sheet_chrome(f, sheet, pad, header_h, f.px(10.0F), title_style);
  }
  f.result.focus_links.push_back(FocusLink{.from = "close"});
  f.result.initial_focus_id = "close";
  return sheet;
}

} // namespace spectrae::ui::detail
