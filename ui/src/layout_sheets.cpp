#include "layout_parts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The sheets that replace the controls.
namespace spectrae::ui::detail {
namespace {

constexpr std::array<LibraryFilter, 6> kLibraryFilters{
    LibraryFilter::All,  LibraryFilter::Liked, LibraryFilter::Calm,
    LibraryFilter::Flow, LibraryFilter::Wild,  LibraryFilter::Hidden,
};

// A side panel shows two columns of cards, a drawer as many of at least this width as fit.
constexpr std::size_t kMinGridColumns = 2;
constexpr float kMinCardWidthDp = 190.0F;
// Tallest side panel in the wide dock, so that its header stays within reach of the controls.
constexpr float kWideDockPanelMaxHeightDp = 600.0F;
// Side panel on TV, wide enough for a Settings row in the TV type sizes.
constexpr float kTvPanelWidthDp = 520.0F;
// Narrowest chip strip that may share the header row of a short library.
constexpr float kMinInlineChipsWidthDp = 160.0F;
// A drawer covers at most this part of the screen's height. On a low screen it covers more, to have
// kDrawerRoomDp for its content, but leaves kDrawerStripDp of the visual, where a message fits, as
// long as it is not lower than kDrawerMinHeightDp itself.
constexpr float kDrawerHeight = 0.75F;
constexpr float kDrawerRoomDp = 480.0F;
constexpr float kDrawerStripDp = 64.0F;
constexpr float kDrawerMinHeightDp = 280.0F;
// Rows and texts stay this wide, padding included, in the middle of a wider drawer.
constexpr float kDrawerColumnDp = 560.0F;

std::string_view sheet_title(const UiState& state) {
  const Language language = state.language;
  switch (state.screen) {
  case UiScreen::None:
  case UiScreen::Controls:
    break;
  case UiScreen::Library:
    return words::kLibrary.in(language);
  case UiScreen::Mood:
    return words::kWhatPlaysNext.in(language);
  case UiScreen::Settings:
    return words::kSettings.in(language);
  case UiScreen::FirstRun:
    return "Spectrae";
  case UiScreen::NoSound:
    return words::kNoSoundYet.in(language);
  case UiScreen::SoundSource:
    return words::kListeningTo.in(language);
  case UiScreen::About:
    return words::kAbout.in(language);
  case UiScreen::License:
    return (state.app_info != nullptr && state.license < state.app_info->licenses.size()
                ? state.app_info->licenses[state.license].title
                : words::kLicense)
        .in(language);
  }
  return "";
}

bool is_drawer(const Frame& f) {
  return ui::is_drawer(f.state.screen, f.result.viewport, f.result.input_mode);
}

// The upper edge of the tallest drawer.
float drawer_top(const Frame& f) {
  const float roomy = f.safe.h - f.px(kDrawerRoomDp);
  const float strip = std::clamp(f.safe.h - f.px(kDrawerMinHeightDp), 0.0F, f.px(kDrawerStripDp));
  const float share = static_cast<float>(f.result.viewport.height) * (1.0F - kDrawerHeight);
  return std::round(std::max(f.safe.y, std::min(share, f.safe.y + std::max(roomy, strip))));
}

// Where a sheet may go: all of it for the tall ones, its bottom for the short ones.
Rect sheet_area(const Frame& f) {
  const UiScreen screen = f.state.screen;
  if (screen == UiScreen::FirstRun) {
    return f.safe;
  }
  if (f.form == FormFactor::Tv) {
    const float width = std::min(f.px(kTvPanelWidthDp), f.safe.w);
    return {f.safe.x + f.safe.w - width, f.safe.y, width, f.safe.h};
  }
  if (is_drawer(f)) {
    const float top = drawer_top(f);
    return {f.safe.x, top, f.safe.w, std::max(0.0F, f.safe.y + f.safe.h - top)};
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

// The part of a sheet its rows and texts take.
Rect sheet_column(const Frame& f, Rect sheet) {
  if (is_drawer(f)) {
    const float width = std::min(sheet.w, f.px(kDrawerColumnDp));
    sheet.x += (sheet.w - width) * 0.5F;
    sheet.w = width;
  }
  return sheet;
}

void add_scroll_indicator(Frame& f, Rect column, Rect content, float scroll, float max_scroll) {
  if (f.form == FormFactor::Tv || max_scroll <= 0.0F || content.h <= 0.0F) {
    return;
  }
  const float width = f.px(3.0F);
  const float inset = std::min(f.px(16.0F), content.h * 0.125F);
  const Rect track{column.x + column.w - f.px(4.0F) - width, content.y + inset, width,
                   content.h - 2.0F * inset};
  const float min_thumb = std::min(f.px(24.0F), track.h * 0.5F);
  const float thumb_h = std::max(min_thumb, track.h * (content.h / (content.h + max_scroll)));
  const Rect thumb{track.x, track.y + (track.h - thumb_h) * (scroll / max_scroll), width, thumb_h};

  f.add(fill_box("sheet_scroll_track", track, f.theme.line, width * 0.5F)).passive = true;
  f.add(fill_box("sheet_scroll_thumb", thumb, f.theme.ink_secondary, width * 0.5F)).passive = true;
}

// The gap above a sheet's header, in a drawer with room for the handle.
float header_pad(const Frame& f, float pad) {
  if (is_drawer(f)) {
    return f.px(is_short(f) ? 14.0F : 20.0F);
  }
  return is_short(f) ? f.px(8.0F) : pad;
}

TextStyle header_style(const Frame& f) {
  if (f.form == FormFactor::Tv) {
    return TextStyle::TvRowTitle;
  }
  const UiScreen screen = f.state.screen;
  const bool tall =
      screen == UiScreen::Library || screen == UiScreen::Settings || screen == UiScreen::About;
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

// The visible `lines` of `text`, which screen readers get in one piece: a box `id` that holds the
// text, and lines `<id>_<n>` that belong to it.
void add_text_lines(Frame& f, std::string_view id, std::string_view text,
                    const std::vector<std::string>& lines, float x, float y, float width,
                    ColorRgba color, TextStyle style, const Rect& clip) {
  const float line_h = f.line(style);
  WidgetBox whole =
      fill_box(std::string(id), {x, y, width, static_cast<float>(lines.size()) * line_h},
               {0, 0, 0, 0}, 0.0F);
  whole.accessible_label = std::string(text);
  whole.passive = true;
  whole.clip_rect = clip;
  f.add(std::move(whole));
  for (std::size_t i = 0; i < lines.size(); ++i) {
    WidgetBox line =
        text_box(std::string(id) + "_" + std::to_string(i), lines[i],
                 {x, y + static_cast<float>(i) * line_h, width, line_h}, color, style, f.text);
    line.clip_rect = clip;
    line.focus_owner = std::string(id);
    f.add(std::move(line));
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
  const std::string_view label = f.tr(words::kSkipFlashing);
  const std::string_view desc = f.tr(words::kSkipFlashingAbout);
  const bool tv = f.form == FormFactor::Tv;
  const TextStyle label_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle desc_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float label_density =
      fit_density(label_style, label, text_w, f.text, std::min(f.dp, f.text));
  const float desc_density =
      fit_density(desc_style, desc, text_w, f.text, std::min(f.dp, f.text) * 0.85F);
  const float label_h = line_height(label_style, label_density);
  const float desc_h = line_height(desc_style, desc_density);
  const float text_top = y + (height - (label_h + desc_h)) * 0.5F;

  WidgetBox target =
      button_box("skip_flashing", f.tr(on ? words::kSwitchOn : words::kSwitchOff, {label}),
                 {x, y, width, height}, f.theme.ink, f.px(f.theme.radius_card));
  target.focus_pad_dp = kRowFocusPadDp;
  target.action = UiAction::ToggleSkipFlashing;
  f.add(std::move(target));
  const auto part = [&f](WidgetBox box) {
    box.focus_owner = "skip_flashing";
    f.add(std::move(box));
  };
  part(text_box("skip_flashing_label", label, {x, text_top, text_w, label_h}, f.theme.ink,
                label_style, label_density));
  part(text_box("skip_flashing_desc", desc, {x, text_top + label_h, text_w, desc_h},
                f.theme.ink_secondary, desc_style, desc_density));

  const float track_x = x + width - track_w;
  const float track_y = y + (height - track_h) * 0.5F;
  WidgetBox track = fill_box("skip_flashing_track", {track_x, track_y, track_w, track_h},
                             on ? f.theme.accent : f.theme.raised, track_h * 0.5F);
  track.passive = true;
  part(std::move(track));
  const float knob_x = on ? track_x + track_w - knob_pad - knob : track_x + knob_pad;
  WidgetBox knob_box = fill_box("skip_flashing_knob", {knob_x, track_y + knob_pad, knob, knob},
                                f.theme.ink, knob * 0.5F);
  knob_box.passive = true;
  part(std::move(knob_box));
}

WidgetBox action_button(std::string id, std::string_view label, Rect rect, ColorRgba fg,
                        ColorRgba bg, TextStyle style, float density, UiAction action) {
  WidgetBox box = text_box(std::move(id), label, rect, fg, style, density, true);
  box.accessible_label = std::string(label);
  box.bg_rgba = bg;
  box.corner_radius = rect.h * 0.5F;
  box.passive = false;
  box.focusable = true;
  box.touch_target = true;
  box.focus_fill = true;
  box.action = action;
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

  const std::string_view title_text = f.tr(words::kFirstRunTitle);
  const std::string_view body_text = f.tr(words::kFirstRunAbout);
  const std::string_view primary_text = f.tr(desktop ? words::kStart : words::kAllowAndStart);
  const std::string_view secondary_text = f.tr(words::kTryDemo);

  const float pad = f.px(f.width_dp < 380.0F ? 16.0F : 24.0F);
  const float max_card_w = two_col ? std::min(f.safe.w, f.px(820.0F))
                           : tv    ? std::min(f.safe.w, f.px(820.0F))
                                   : std::min(f.safe.w, f.px(460.0F));
  const float card_x = f.safe.x + (f.safe.w - max_card_w) * 0.5F;
  const float inner_w = std::max(0.0F, max_card_w - 2.0F * pad);
  const float col_gap = f.px(28.0F);
  const float left_w = two_col ? (inner_w - col_gap) * 0.53F : inner_w;
  const float right_w = two_col ? inner_w - col_gap - left_w : inner_w;

  const TextStyle title_style = tv ? TextStyle::TvTitle : TextStyle::Title;
  const TextStyle body_style = tv ? TextStyle::TvAuthor : TextStyle::Paragraph;
  const TextStyle warn_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle switch_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle switch_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;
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
    warn_lines = wrap_lines(warn_style, f.tr(words::kFlashingWarning), left_w, text_d);
    const float title_h = static_cast<float>(title_lines.size()) * title_lh;
    const float body_h = static_cast<float>(body_lines.size()) * body_lh;
    const float warn_h = static_cast<float>(warn_lines.size()) * warn_lh;
    left_raw = logo_size + title_h + body_h + warn_h;
    switch_h = std::max(f.px(52.0F), line_height(switch_style, text_d) +
                                         line_height(switch_sub_style, text_d) + f.px(8.0F));
    primary_h = std::max(f.px(52.0F), line_height(btn_style, text_d) + f.px(16.0F));
    secondary_h = std::max(f.px(48.0F), line_height(btn_style, text_d) + f.px(12.0F));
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

  const float primary_d =
      fit_density(btn_style, primary_text, right_w - f.px(24.0F), text_d, std::min(f.dp, text_d));
  f.add(action_button("allow_and_start", primary_text, {right_x, ry, right_w, primary_h},
                      f.theme.ink_on_accent, f.theme.accent, btn_style, primary_d,
                      UiAction::AcceptFirstRun));
  ry += primary_h + gap;

  std::vector<FocusLink>& links = f.result.focus_links;
  if (desktop) {
    links.push_back(FocusLink{.from = "skip_flashing", .down = "allow_and_start"});
    links.push_back(FocusLink{.from = "allow_and_start", .up = "skip_flashing"});
  } else {
    const float secondary_d = fit_density(btn_style, secondary_text, right_w - f.px(24.0F), text_d,
                                          std::min(f.dp, text_d));
    f.add(action_button("demo_beat", secondary_text, {right_x, ry, right_w, secondary_h},
                        f.theme.ink, f.theme.raised, btn_style, secondary_d,
                        UiAction::StartDemoBeat));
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
  const bool missing = f.state.audio_permission_missing;
  const bool has_alt_button = missing || f.state.microphone_supported;

  const std::string_view title_text = f.tr(words::kNoSoundYet);
  const std::string_view body_text = f.tr(missing ? words::kNoAccessAbout : words::kNoSoundAbout);
  const std::string_view alt_text = f.tr(missing ? words::kAllowAccess : words::kUseMicrophone);
  const std::string_view ok_text = f.tr(words::kGotIt);

  Rect area = sheet_area(f);
  if (f.form == FormFactor::Dock) {
    const float margin = f.px(f.width_dp < 380.0F ? 8.0F : 16.0F);
    const float bottom = f.px(20.0F);
    area = {f.safe.x + margin, f.safe.y + margin, std::max(0.0F, f.safe.w - 2.0F * margin),
            std::max(0.0F, f.safe.h - margin - bottom)};
  }

  const bool tv = f.form == FormFactor::Tv;
  const TextStyle prompt_style = tv ? TextStyle::TvRowTitle : TextStyle::Prompt;
  const TextStyle body_style = tv ? TextStyle::TvAuthor : TextStyle::Paragraph;
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;
  const float pad = f.px(20.0F);
  const float gap = f.px(14.0F);
  const float btn_gap = f.px(10.0F);
  const float inner_w = std::max(0.0F, area.w - 2.0F * pad);
  const float icon_size = f.px(tv ? 32.0F : 24.0F);
  const float icon_gap = f.px(10.0F);
  const float title_w = std::max(0.0F, inner_w - icon_size - icon_gap);
  const float title_d =
      fit_density(prompt_style, title_text, title_w, f.text, std::min(f.dp, f.text));
  const float header_h = std::max(icon_size, line_height(prompt_style, title_d));
  const float body_lh = line_height(body_style, f.text);
  const std::vector<std::string> body_lines = wrap_lines(body_style, body_text, inner_w, f.text);
  const float body_h = static_cast<float>(body_lines.size()) * body_lh;

  const float btn_h = std::max(f.px(48.0F), line_height(btn_style, f.text) + f.px(16.0F));
  const float btn_pad = f.px(24.0F);
  const float alt_needed = measure_text(btn_style, alt_text, f.text) + btn_pad;
  const float ok_needed = measure_text(btn_style, ok_text, f.text) + btn_pad;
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
                 f.theme.ink, prompt_style, title_d));
  y += header_h + gap;
  add_wrapped(f, "no_sound_body", body_lines, x, y, inner_w, body_lh, f.theme.ink_secondary,
              body_style, f.text);
  y += gap;

  std::vector<FocusLink>& links = f.result.focus_links;
  const std::string alt_id = missing ? "allow_access" : "use_microphone";
  const UiAction alt_action = missing ? UiAction::AllowAudioAccess : UiAction::UseMicrophone;
  const ColorRgba alt_bg = missing ? f.theme.accent : f.theme.raised;
  const ColorRgba alt_fg = missing ? f.theme.ink_on_accent : f.theme.ink;
  if (!has_alt_button) {
    const float ok_d =
        fit_density(btn_style, ok_text, inner_w - f.px(16.0F), f.text, std::min(f.dp, f.text));
    f.add(action_button("got_it", ok_text, {x, y, inner_w, btn_h}, f.theme.ink, f.theme.raised,
                        btn_style, ok_d, UiAction::DismissNoSound));
    links.push_back(FocusLink{.from = "got_it"});
  } else if (side_by_side) {
    const float half_w = (inner_w - btn_gap) * 0.5F;
    const float alt_w = std::max(half_w, std::min(alt_needed, inner_w - btn_gap - ok_needed));
    const float ok_w = inner_w - btn_gap - alt_w;
    f.add(action_button(alt_id, alt_text, {x, y, alt_w, btn_h}, alt_fg, alt_bg, btn_style, f.text,
                        alt_action));
    f.add(action_button("got_it", ok_text, {x + alt_w + btn_gap, y, ok_w, btn_h}, f.theme.ink,
                        f.theme.raised, btn_style, f.text, UiAction::DismissNoSound));
    links.push_back(FocusLink{.from = alt_id, .left = "got_it", .right = "got_it"});
    links.push_back(FocusLink{.from = "got_it", .left = alt_id, .right = alt_id});
  } else {
    const float alt_d =
        fit_density(btn_style, alt_text, inner_w - f.px(16.0F), f.text, std::min(f.dp, f.text));
    const float ok_d =
        fit_density(btn_style, ok_text, inner_w - f.px(16.0F), f.text, std::min(f.dp, f.text));
    f.add(action_button(alt_id, alt_text, {x, y, inner_w, btn_h}, alt_fg, alt_bg, btn_style, alt_d,
                        alt_action));
    f.add(action_button("got_it", ok_text, {x, y + btn_h + btn_gap, inner_w, btn_h}, f.theme.ink,
                        f.theme.raised, btn_style, ok_d, UiAction::DismissNoSound));
    links.push_back(FocusLink{.from = alt_id, .down = "got_it"});
    links.push_back(FocusLink{.from = "got_it", .up = alt_id});
  }
  f.result.initial_focus_id = missing ? "allow_access" : "got_it";
  return card;
}

// Names the way to like that the input has. The TV rows have their own empty text.
const Phrase& empty_library_text(LibraryFilter filter, bool pointer) {
  switch (filter) {
  case LibraryFilter::All:
    return words::kNoVisuals;
  case LibraryFilter::Liked:
    return pointer ? words::kNothingLikedPointer : words::kNothingLikedTouch;
  case LibraryFilter::Hidden:
    return words::kNothingHidden;
  default:
    return words::kNoVisualsInMood;
  }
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

} // namespace

std::string card_accessible_label(const Frame& f, const VisualItem& item, bool current,
                                  bool show_flashes) {
  // What a press does comes first where it does not play the visual.
  std::string label = item.hidden ? f.tr(words::kCardRestore, {item.title}) : item.title;
  const auto add = [&label](std::string_view part) {
    label += ", ";
    label += part;
  };
  if (!item.author.empty()) {
    add(item.author);
  }
  if (current) {
    add(f.tr(words::kCardPlaying));
  }
  if (item.liked) {
    add(f.tr(words::kCardLiked));
  }
  if (show_flashes) {
    add(f.tr(words::kCardFlashes));
  }
  return label;
}

namespace {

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
  const std::string_view words = sheet_title(f.state);
  WidgetBox title =
      text_box(std::string(header_id), words, title_rect, f.theme.ink, title_style,
               fit_density(title_style, words, title_rect.w, f.text, std::min(f.dp, f.text)));
  title.passive = false; // Cards scrolled under it must not take its click.
  WidgetBox button =
      button_box("close", std::string(f.tr(words::kClose)),
                 {close_x, sheet.y + pad_y, close, row_h}, f.theme.ink, close * 0.5F);
  button.bg_rgba = f.theme.raised;
  button.icon = IconId::Close;
  button.icon_px = f.px(24.0F);
  button.action = UiAction::CloseScreen;
  if (height < 2.0F * pad_top + header_h) {
    title.clip_rect = sheet;
    button.clip_rect = sheet;
  }
  f.add(std::move(title));
  f.add(std::move(button));
}

// The fill behind a sheet. Returns the part of the screen it covers.
Rect add_sheet_panel(Frame& f, std::string id, const Rect& sheet) {
  const float radius = f.px(f.theme.radius_panel);
  if (is_drawer(f)) {
    // A drawer runs into the screen's edge, below the insets too: its rounded lower corners are
    // past it, so no visual shows around them.
    const float width = static_cast<float>(f.result.viewport.width);
    const float height = static_cast<float>(f.result.viewport.height);
    WidgetBox panel = fill_box(std::move(id), {0.0F, sheet.y, width, height - sheet.y + radius},
                               f.theme.solid, radius);
    panel.clip_rect = Rect{0.0F, 0.0F, width, height};
    f.add(std::move(panel));
    const float handle_w = f.px(36.0F);
    const float handle_h = f.px(4.0F);
    WidgetBox handle = fill_box("drawer_handle",
                                {sheet.x + (sheet.w - handle_w) * 0.5F,
                                 sheet.y + f.px(is_short(f) ? 5.0F : 8.0F), handle_w, handle_h},
                                f.theme.ink_secondary, handle_h * 0.5F);
    handle.passive = true;
    f.add(std::move(handle));
    f.result.drawer_rect = {0.0F, sheet.y, width, height - sheet.y};
    return f.result.drawer_rect;
  }
  f.add(fill_box(std::move(id), sheet, f.theme.solid, radius));
  return sheet;
}

Rect add_sheet_chrome(Frame& f, std::string id, const Rect& sheet, float pad, float pad_top,
                      float header_h, float gap, TextStyle title_style) {
  const Rect panel = add_sheet_panel(f, std::move(id), sheet);
  add_sheet_header(f, sheet_column(f, sheet), pad, pad_top, header_h, gap, title_style,
                   "sheet_header");
  return panel;
}

// A full-width button centered on one line of text.
WidgetBox sheet_button(const Frame& f, std::string id, std::string_view label, Rect rect,
                       TextStyle style, ColorRgba bg, float text_pad_x, float radius, bool selected,
                       UiAction action, UiActionArgs args = {}) {
  const float avail = std::max(0.0F, rect.w - 2.0F * text_pad_x);
  const float density = fit_density(style, label, avail, f.text, std::min(f.dp, f.text) * 0.65F);
  WidgetBox box = text_box(std::move(id), label, rect, f.theme.ink, style, density, true);
  box.available_text_width_px = avail;
  box.label = ellipsize(style, label, avail, density);
  box.text_width_px = measure_text(style, box.label, density);
  box.bg_rgba = bg;
  box.corner_radius = radius;
  box.passive = false;
  box.focusable = true;
  box.touch_target = true;
  box.focus_fill = true;
  box.action = action;
  box.action_args = std::move(args);
  if (selected) {
    mark_on(f, box);
  }
  return box;
}

std::string pace_label(int seconds) {
  if (seconds > 0 && seconds % 60 == 0) {
    return std::to_string(seconds / 60) + " min";
  }
  return std::to_string(seconds) + " s";
}

Rect layout_mood_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const bool compact_y = area.h < f.px(390.0F);
  const float pad = f.px(compact_y ? 14.0F : 16.0F);
  const float pad_top = is_drawer(f) ? header_pad(f, pad) : pad;
  const float gap = f.px(compact_y ? 10.0F : 12.0F);
  const float card_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;
  const TextStyle pill_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const TextStyle pace_label_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float btn_h = std::max(f.px(48.0F), f.line(btn_style) + f.px(16.0F));
  const Rect column = sheet_column(f, area);
  const float inner_w = std::max(0.0F, column.w - 2.0F * pad);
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
  // A saved pace that no part offers lights none up, so the label says it.
  std::string pace_prompt(f.tr(words::kChangeEvery));
  if (std::none_of(kPaces.begin(), kPaces.end(), [&state](const PaceSpec& spec) {
        return spec.seconds == state.interval_seconds;
      })) {
    pace_prompt = f.tr(words::kChangeEveryOther, {pace_label(state.interval_seconds)});
  }
  const float pace_label_density =
      fit_density(pace_label_style, pace_prompt, inner_w, f.text, std::min(f.dp, f.text) * 0.75F);
  const float pace_label_h = line_height(pace_label_style, pace_label_density);
  const float pace_label_gap = f.px(8.0F);
  const float card_w = std::max(f.px(48.0F), (inner_w - 2.0F * card_gap) / 3.0F);
  const float fixed_h =
      pad_top + pad + header_h + gap + gap + btn_h + gap + pace_label_h + pace_label_gap + btn_h;
  const float max_card_h = std::max(f.px(56.0F), area.h - fixed_h);
  const float card_h = std::clamp(card_w, f.px(56.0F), max_card_h);
  const float height = std::min(area.h, fixed_h + card_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};

  add_sheet_chrome(f, "sheet_panel", sheet, pad, pad_top, header_h, card_gap, title_style);

  const float item_x = column.x + pad;
  const float card_y = sheet.y + pad_top + header_h + gap;
  const float radius_card = f.px(f.theme.radius_card);

  struct MoodCardSpec {
    std::string_view id;
    std::string_view pill_id;
    std::string_view label_id;
    core::PlaybackPool pool;
  };
  constexpr std::array<MoodCardSpec, 3> kMoodCards{{
      {"mood_calm", "mood_calm_pill", "mood_calm_label", core::PlaybackPool::Calm},
      {"mood_flow", "mood_flow_pill", "mood_flow_label", core::PlaybackPool::Flow},
      {"mood_wild", "mood_wild_pill", "mood_wild_label", core::PlaybackPool::Wild},
  }};

  const float pill_inset = f.px(8.0F);
  const float pill_pad_x = f.px(10.0F);
  const float pill_pad_y = f.px(4.0F);
  const float max_pill_w = std::max(0.0F, card_w - 2.0F * pill_inset);

  for (std::size_t i = 0; i < kMoodCards.size(); ++i) {
    const MoodCardSpec& spec = kMoodCards[i];
    const Rect card_rect{item_x + static_cast<float>(i) * (card_w + card_gap), card_y, card_w,
                         card_h};
    const std::string_view label = pool_label(spec.pool, state.language);
    const bool selected = state.pool == spec.pool;
    WidgetBox card =
        button_box(std::string(spec.id), std::string(label), card_rect, f.theme.ink, radius_card);
    card.image_key = state.mood_thumbnails[i];
    card.image_placeholder_rgba = f.theme.raised;
    if (card.image_key.empty()) {
      card.bg_rgba = f.theme.raised;
    }
    card.focus_fill = false;
    card.focus_ring_dp = tv ? kCardFocusRingDp : 0.0F;
    card.action = UiAction::SetPool;
    card.action_args.pool = spec.pool;
    if (selected) {
      mark_on(f, card);
    }
    f.add(std::move(card));

    const float pill_density =
        fit_density(pill_style, label, std::max(0.0F, max_pill_w - 2.0F * pill_pad_x), f.text,
                    std::min(f.dp, f.text) * 0.65F);
    const float pill_text_w = std::ceil(measure_text(pill_style, label, pill_density));
    const float pill_w = std::min(max_pill_w, pill_text_w + 2.0F * pill_pad_x);
    const float pill_h = std::min(std::max(0.0F, card_h - 2.0F * pill_inset),
                                  line_height(pill_style, pill_density) + 2.0F * pill_pad_y);
    const Rect pill_rect{card_rect.x + pill_inset, card_rect.y + card_rect.h - pill_inset - pill_h,
                         pill_w, pill_h};
    WidgetBox pill = fill_box(std::string(spec.pill_id), pill_rect, f.theme.pane, pill_h * 0.5F);
    pill.passive = true;
    f.add(std::move(pill));
    f.add(text_box(std::string(spec.label_id), label, pill_rect, f.theme.ink, pill_style,
                   pill_density, true));
  }

  const float pool_y = card_y + card_h + gap;
  const float pool_w = std::max(f.px(48.0F), (inner_w - card_gap) * 0.5F);
  struct PoolButtonSpec {
    std::string_view id;
    core::PlaybackPool pool;
  };
  constexpr std::array<PoolButtonSpec, 2> kPoolButtons{{
      {"pool_everything", core::PlaybackPool::Everything},
      {"pool_liked", core::PlaybackPool::Liked},
  }};
  for (std::size_t i = 0; i < kPoolButtons.size(); ++i) {
    const PoolButtonSpec& spec = kPoolButtons[i];
    const bool selected = state.pool == spec.pool;
    f.add(sheet_button(
        f, std::string(spec.id), pool_label(spec.pool, state.language),
        {item_x + static_cast<float>(i) * (pool_w + card_gap), pool_y, pool_w, btn_h}, btn_style,
        f.theme.raised, f.px(8.0F), radius_card, selected, UiAction::SetPool, {.pool = spec.pool}));
  }

  const float pace_label_y = pool_y + btn_h + gap;
  f.add(text_box("pace_label", pace_prompt, {item_x, pace_label_y, inner_w, pace_label_h},
                 f.theme.ink, pace_label_style, pace_label_density));

  const float pace_y = pace_label_y + pace_label_h + pace_label_gap;
  f.add(fill_box("pace_track", {item_x, pace_y, inner_w, btn_h}, f.theme.raised, radius_card));

  const float seg_w = inner_w * 0.25F;
  for (std::size_t i = 0; i < kPaces.size(); ++i) {
    const PaceSpec& spec = kPaces[i];
    const bool selected = state.interval_seconds == spec.seconds;
    f.add(sheet_button(f, std::string(spec.id), spec.label,
                       {item_x + static_cast<float>(i) * seg_w, pace_y, seg_w, btn_h}, btn_style,
                       ColorRgba{0, 0, 0, 0}, f.px(4.0F), radius_card, selected, UiAction::SetPace,
                       {.seconds = spec.seconds}));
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

struct LibraryMetrics {
  Rect sheet{};
  TextStyle title_style = TextStyle::SheetTitle;
  TextStyle name_style = TextStyle::Label;
  TextStyle author_style = TextStyle::Caption;
  TextStyle chip_style = TextStyle::Label;
  bool compact = false;
  float pad = 0.0F;
  float pad_top = 0.0F;
  float header_h = 0.0F;
  float header_gap = 0.0F;
  float section_gap = 0.0F;
  float grid_top_gap = 0.0F;
  float inner_w = 0.0F;
  float content_x = 0.0F;
  bool cache_valid = false;
  LibraryCounts counts{};
  std::size_t filtered_count = 0;
  float chip_h = 0.0F;
  float chip_pad_x = 0.0F;
  float chip_gap = 0.0F;
  float col_gap = 0.0F;
  float row_gap = 0.0F;
  std::size_t columns = kMinGridColumns;
  float card_w = 0.0F;
  float thumb_h = 0.0F;
  float text_gap = 0.0F;
  float name_h = 0.0F;
  float author_h = 0.0F;
  float card_h = 0.0F;
  float row_stride = 0.0F;
};

struct LibraryChipsLayout {
  std::array<std::string, kLibraryFilters.size()> labels{};
  std::array<float, kLibraryFilters.size()> widths{};
  std::array<Rect, kLibraryFilters.size()> rects{};
  std::array<std::size_t, kLibraryFilters.size()> rows{};
  float content_w = 0.0F;
  float title_w = 0.0F;
  bool inline_chips = false;
  float row_h = 0.0F;
  float header_bottom = 0.0F;
  std::size_t last_row = 0;
  float bottom = 0.0F;
  bool show = false;
  Rect clip_rect{};
  float max_scroll = 0.0F;
  float scroll = 0.0F;
};

struct LibraryGridLayout {
  std::vector<std::pair<std::size_t, std::string>> laid_out_cards{};
  std::string first_visible_card{};
  std::size_t visible_row_offset = 0;
};

LibraryMetrics measure_library_metrics(const Frame& f) {
  const UiState& state = f.state;
  LibraryMetrics m;
  m.sheet = sheet_area(f);
  m.title_style = header_style(f);
  m.compact = is_short(f);
  m.pad = f.px(16.0F);
  m.pad_top = header_pad(f, m.pad);
  m.header_h = std::max(f.px(48.0F), f.line(m.title_style));
  m.header_gap = f.px(10.0F);
  m.section_gap = f.px(m.compact ? 8.0F : 12.0F);
  m.grid_top_gap = f.px(m.compact ? 8.0F : 16.0F);
  m.inner_w = std::max(0.0F, m.sheet.w - 2.0F * m.pad);
  m.content_x = m.sheet.x + m.pad;

  m.cache_valid = state.library_cache != nullptr &&
                  state.library_cache->counts.total() == state.visuals.size() &&
                  state.library_cache->filter == state.library_filter &&
                  state.library_cache->filtered_indices.size() ==
                      state.library_cache->counts.count_for(state.library_filter);
  m.counts = m.cache_valid ? state.library_cache->counts : count_library_visuals(state.visuals);
  m.filtered_count = m.counts.count_for(state.library_filter);

  m.chip_h = std::max(f.px(48.0F), f.line(m.chip_style) + f.px(12.0F));
  m.chip_pad_x = f.px(14.0F);
  m.chip_gap = f.px(8.0F);

  // 16:9 card metrics.
  m.col_gap = f.px(12.0F);
  const auto fitting =
      static_cast<std::size_t>((m.inner_w + m.col_gap) / (f.px(kMinCardWidthDp) + m.col_gap));
  m.columns = is_drawer(f) ? std::max(kMinGridColumns, fitting) : kMinGridColumns;
  m.row_gap = f.px(m.compact ? 10.0F : 16.0F);
  m.card_w = std::max(0.0F, m.inner_w - static_cast<float>(m.columns - 1U) * m.col_gap) /
             static_cast<float>(m.columns);
  m.thumb_h = m.card_w * 9.0F / 16.0F;
  m.text_gap = f.px(6.0F);
  m.name_h = f.line(m.name_style);
  m.author_h = f.line(m.author_style);
  m.card_h = m.thumb_h + m.text_gap + m.name_h + m.author_h;
  m.row_stride = m.card_h + m.row_gap;
  return m;
}

LibraryChipsLayout layout_library_chips(const Frame& f, const LibraryMetrics& m) {
  const UiState& state = f.state;
  LibraryChipsLayout chips;
  for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
    const LibraryFilter filter = kLibraryFilters[i];
    chips.labels[i] = std::string(library_filter_label(filter, state.language)) + " " +
                      std::to_string(m.counts.count_for(filter));
    const float text_w = std::ceil(measure_text(m.chip_style, chips.labels[i], f.text));
    chips.widths[i] = std::max(f.px(48.0F), text_w + 2.0F * m.chip_pad_x);
    chips.content_w += chips.widths[i] + (i > 0U ? m.chip_gap : 0.0F);
  }
  // A short sheet shows the chips between the title and Close, when enough of them fits there.
  chips.title_w = std::ceil(measure_text(m.title_style, sheet_title(state), f.text));
  const float inline_x = m.content_x + chips.title_w + m.header_gap;
  const float inline_w = m.content_x + m.inner_w - f.px(48.0F) - m.header_gap - inline_x;
  // A mouse cannot drag the strip: there the chips wrap below the title instead.
  const bool wrap_chips = f.pointer();
  chips.inline_chips = m.compact && !wrap_chips && inline_w >= f.px(kMinInlineChipsWidthDp);
  chips.row_h = std::max(m.header_h, chips.inline_chips ? m.chip_h : 0.0F);
  chips.header_bottom = m.sheet.y + m.pad_top + chips.row_h;
  const float chips_x = chips.inline_chips ? inline_x : m.content_x;
  const float chips_w = chips.inline_chips ? inline_w : m.inner_w;
  const float chips_y = chips.inline_chips ? m.sheet.y + m.pad_top + (chips.row_h - m.chip_h) * 0.5F
                                           : chips.header_bottom + m.section_gap;
  // Where each chip is in the strip before it scrolls.
  float chip_x = chips_x;
  float chip_y = chips_y;
  for (std::size_t i = 0; i < chips.rects.size(); ++i) {
    if (wrap_chips && i > 0U && chip_x + chips.widths[i] > chips_x + chips_w) {
      chip_x = chips_x;
      chip_y += m.chip_h + m.chip_gap;
      ++chips.last_row;
    }
    chips.rects[i] = {chip_x, chip_y, chips.widths[i], m.chip_h};
    chips.rows[i] = chips.last_row;
    chip_x += chips.widths[i] + m.chip_gap;
  }
  chips.bottom = chip_y + m.chip_h;
  chips.show = m.sheet.y + m.sheet.h >= chips.bottom;
  chips.clip_rect = {chips_x, chips_y, chips_w, chips.show ? chips.bottom - chips_y : 0.0F};
  chips.max_scroll = chips.show && !wrap_chips ? std::max(0.0F, chips.content_w - chips_w) : 0.0F;
  const float raw_chip_scroll =
      std::isfinite(state.library_chip_scroll_offset) ? state.library_chip_scroll_offset : 0.0F;
  chips.scroll = std::clamp(raw_chip_scroll, 0.0F, chips.max_scroll);
  for (Rect& rect : chips.rects) {
    rect.x -= chips.scroll;
  }
  return chips;
}

std::vector<std::string> add_library_chips(Frame& f, const LibraryMetrics& m,
                                           const LibraryChipsLayout& chips) {
  std::vector<std::string> chip_ids;
  if (!chips.show) {
    return chip_ids;
  }
  const UiState& state = f.state;
  chip_ids.reserve(kLibraryFilters.size());
  for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
    const LibraryFilter filter = kLibraryFilters[i];
    const bool selected = filter == state.library_filter;
    std::string id = library_chip_id(filter);
    WidgetBox chip = button_box(id,
                                words::kChipCount.in(state.language, m.counts.count_for(filter),
                                                     library_filter_label(filter, state.language)),
                                chips.rects[i], f.theme.ink, m.chip_h * 0.5F);
    chip.bg_rgba = f.theme.raised;
    if (selected) {
      mark_on(f, chip);
    }
    chip.text_style = m.chip_style;
    chip.text_density = f.text;
    chip.center_text = true;
    chip.text_width_px = measure_text(m.chip_style, chips.labels[i], f.text);
    chip.available_text_width_px =
        std::max(chip.text_width_px, chips.widths[i] - 2.0F * m.chip_pad_x);
    chip.label = chips.labels[i];
    chip.clip_rect = chips.clip_rect;
    chip.action = UiAction::SetLibraryFilter;
    chip.action_args.filter = filter;
    f.add(std::move(chip));
    chip_ids.push_back(std::move(id));
  }
  return chip_ids;
}

std::string add_library_card(Frame& f, const LibraryMetrics& m, const Rect& grid_rect, float scroll,
                             std::size_t filtered_idx, const VisualItem& item) {
  const UiState& state = f.state;
  const float radius_card = f.px(f.theme.radius_card);
  const float badge_inset = f.px(6.0F);
  const float heart_side = f.px(28.0F);
  const float heart_icon = f.px(16.0F);
  const float flash_h = std::max(f.px(22.0F), f.line(TextStyle::Caption) + f.px(4.0F));
  const float flash_pad_x = f.px(8.0F);

  const std::size_t row = filtered_idx / m.columns;
  const std::size_t col = filtered_idx % m.columns;
  const float card_x = m.content_x + static_cast<float>(col) * (m.card_w + m.col_gap);
  const float card_y = grid_rect.y + static_cast<float>(row) * m.row_stride - scroll;
  const bool current = !state.visual_id.empty() && item.id == state.visual_id;
  const bool show_flashes = state.skip_flashing && item.flashing;
  std::string id = library_card_id(filtered_idx);

  // Interactive card target (covers thumbnail + title + author).
  WidgetBox card = button_box(id, card_accessible_label(f, item, current, show_flashes),
                              {card_x, card_y, m.card_w, m.card_h}, f.theme.ink, radius_card);
  card.focus_fill = false;
  card.active = current;
  card.clip_rect = grid_rect;
  card.action = item.hidden ? UiAction::RestoreVisual : UiAction::SelectPreset;
  card.action_args.visual_id = item.id;
  f.add(std::move(card));

  const Rect thumb_rect{card_x, card_y, m.card_w, m.thumb_h};

  // Placeholder fill, covered when the thumbnail image loads. The name is below.
  WidgetBox thumb_bg = fill_box("library_thumb_bg_" + std::to_string(filtered_idx), thumb_rect,
                                f.theme.raised, radius_card);
  thumb_bg.passive = true;
  thumb_bg.clip_rect = grid_rect;
  f.add(std::move(thumb_bg));

  // Thumbnail image (transparent while missing, so the fill shows) and optional 3 dp orange
  // outline on the playing visual.
  if (!item.thumbnail.empty() || current) {
    WidgetBox thumb = fill_box("library_thumb_" + std::to_string(filtered_idx), thumb_rect,
                               {0, 0, 0, 0}, radius_card);
    thumb.image_key = item.thumbnail;
    if (current) {
      mark_on(f, thumb);
    }
    thumb.passive = true;
    thumb.clip_rect = grid_rect;
    f.add(std::move(thumb));
  }

  // Optional Flashes badge (top-left, on `pane`).
  if (show_flashes) {
    const std::string_view flashes = f.tr(words::kFlashes);
    const float max_pill_w = std::max(0.0F, thumb_rect.w - 2.0F * badge_inset -
                                                (item.liked ? heart_side + f.px(4.0F) : 0.0F));
    const float max_text_w = std::max(0.0F, max_pill_w - 2.0F * flash_pad_x);
    const float flash_density =
        fit_density(TextStyle::Caption, flashes, max_text_w, f.text, std::min(f.dp, f.text));
    const float text_w = std::ceil(measure_text(TextStyle::Caption, flashes, flash_density));
    const float pill_w = std::min(max_pill_w, text_w + 2.0F * flash_pad_x);
    if (pill_w > 0.0F) {
      WidgetBox badge =
          text_box("library_flashes_" + std::to_string(filtered_idx), flashes,
                   {thumb_rect.x + badge_inset, thumb_rect.y + badge_inset, pill_w, flash_h},
                   f.theme.ink, TextStyle::Caption, flash_density, true);
      badge.available_text_width_px = std::max(badge.text_width_px, pill_w - 2.0F * flash_pad_x);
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
    WidgetBox badge = icon_box("library_heart_" + std::to_string(filtered_idx), IconId::HeartFilled,
                               badge_rect, f.theme.ink, heart_icon);
    badge.bg_rgba = f.theme.pane;
    badge.corner_radius = heart_side * 0.5F;
    badge.clip_rect = grid_rect;
    f.add(std::move(badge));
  }

  // What a press on a hidden visual does (bottom left, on `pane`).
  if (item.hidden) {
    const std::string_view restore = f.tr(words::kRestore);
    const float text_w = std::ceil(measure_text(TextStyle::Caption, restore, f.text));
    const float pill_w = text_w + 2.0F * flash_pad_x;
    WidgetBox badge =
        text_box("library_restore_" + std::to_string(filtered_idx), restore,
                 {thumb_rect.x + badge_inset, thumb_rect.y + thumb_rect.h - badge_inset - flash_h,
                  pill_w, flash_h},
                 f.theme.ink, TextStyle::Caption, f.text, true);
    badge.bg_rgba = f.theme.pane;
    badge.corner_radius = std::min(flash_h * 0.5F, f.px(10.0F));
    badge.clip_rect = grid_rect;
    f.add(std::move(badge));
  }

  // Name and author below the thumbnail.
  const float name_y = thumb_rect.y + thumb_rect.h + m.text_gap;
  WidgetBox name =
      text_box("library_name_" + std::to_string(filtered_idx), item.title,
               {card_x, name_y, m.card_w, m.name_h}, f.theme.ink, m.name_style, f.text);
  name.clip_rect = grid_rect;
  f.add(std::move(name));

  if (!item.author.empty()) {
    WidgetBox author = text_box("library_author_" + std::to_string(filtered_idx), item.author,
                                {card_x, name_y + m.name_h, m.card_w, m.author_h},
                                f.theme.ink_secondary, m.author_style, f.text);
    author.clip_rect = grid_rect;
    f.add(std::move(author));
  }

  return id;
}

void add_library_empty_state(Frame& f, const LibraryMetrics& m, const Rect& grid_rect) {
  const std::string_view message = f.tr(empty_library_text(f.state.library_filter, f.pointer()));
  const float max_text_w = std::max(0.0F, m.inner_w - 2.0F * m.pad);
  const std::vector<std::string> lines = wrap_text(TextStyle::Body, message, max_text_w, f.text);
  const float line_h = f.line(TextStyle::Body);
  const float total_h = static_cast<float>(lines.size()) * line_h;
  // The hidden list shows the icon of the button that fills it.
  const float icon_size = f.px(32.0F);
  const float icon_h = icon_size + f.px(12.0F);
  const bool show_icon =
      f.state.library_filter == LibraryFilter::Hidden && grid_rect.h >= total_h + icon_h;
  float ly =
      grid_rect.y + std::max(0.0F, (grid_rect.h - total_h - (show_icon ? icon_h : 0.0F)) * 0.5F);
  if (show_icon) {
    f.add(icon_box("library_empty_icon", IconId::Hide,
                   {m.content_x + m.pad, ly, max_text_w, icon_size}, f.theme.ink_secondary,
                   icon_size));
    ly += icon_h;
  }
  for (std::size_t i = 0; i < lines.size(); ++i) {
    WidgetBox line = text_box(i == 0U ? "library_empty" : "library_empty_" + std::to_string(i),
                              lines[i], {m.content_x + m.pad, ly, max_text_w, line_h},
                              f.theme.ink_secondary, TextStyle::Body, f.text, true);
    line.clip_rect = grid_rect;
    f.add(std::move(line));
    ly += line_h;
  }
}

LibraryGridLayout layout_library_grid(Frame& f, const LibraryMetrics& m, const Rect& grid_rect,
                                      float scroll, std::size_t row_count) {
  LibraryGridLayout grid;
  const UiState& state = f.state;
  const auto first_visible_row =
      static_cast<std::size_t>(std::max(0.0F, std::floor(scroll / m.row_stride)));
  const auto last_visible_row =
      static_cast<std::size_t>(std::max(0.0F, std::floor((scroll + grid_rect.h) / m.row_stride)));
  const std::size_t first_row = first_visible_row > 0U ? first_visible_row - 1U : 0U;
  const std::size_t end_row = std::min(row_count, last_visible_row + 2U);
  const std::size_t first_idx = first_row * m.columns;
  const std::size_t end_idx = std::min(m.filtered_count, end_row * m.columns);
  const std::size_t visible_idx = first_visible_row * m.columns;
  if (visible_idx < m.filtered_count) {
    grid.first_visible_card = library_card_id(visible_idx);
  }

  grid.laid_out_cards.reserve(end_idx - first_idx);
  if (m.cache_valid) {
    const std::vector<std::size_t>& indices = state.library_cache->filtered_indices;
    for (std::size_t i = first_idx; i < end_idx; ++i) {
      grid.laid_out_cards.emplace_back(
          i, add_library_card(f, m, grid_rect, scroll, i, state.visuals[indices[i]]));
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
        grid.laid_out_cards.emplace_back(match,
                                         add_library_card(f, m, grid_rect, scroll, match, item));
      }
      ++match;
    }
  }
  if (visible_idx >= first_idx && (visible_idx - first_idx) < grid.laid_out_cards.size()) {
    grid.visible_row_offset = visible_idx - first_idx;
  }
  return grid;
}

enum class ChipRow : std::uint8_t { Separate, BesideClose };

void link_library_focus(Frame& f, const LibraryMetrics& m, const LibraryChipsLayout& chips,
                        const std::vector<std::string>& chip_ids, const std::string& restore_id,
                        const LibraryGridLayout& grid, ChipRow chip_row_mode) {
  // Focus links: close -> chips -> Restore all, if there -> first visible row of cards.
  const bool restore_all = !restore_id.empty();
  const bool chips_beside_close = chip_row_mode == ChipRow::BesideClose;
  std::vector<FocusLink>& links = f.result.focus_links;
  const std::string first_chip = chip_ids.empty() ? "" : library_chip_id(f.state.library_filter);
  const std::string first_card =
      grid.laid_out_cards.empty() ? "" : grid.laid_out_cards.front().second;
  const std::string top_card =
      !grid.first_visible_card.empty() ? grid.first_visible_card : first_card;
  const std::string chip_down_fallback = restore_all ? restore_id : top_card;
  if (restore_all) {
    links.push_back(FocusLink{
        .from = restore_id, .up = first_chip.empty() ? "close" : first_chip, .down = top_card});
  }

  // Chips in the header row form one ring with Close.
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
    return m.content_x + static_cast<float>(col) * (m.card_w + m.col_gap) + m.card_w * 0.5F;
  };
  const auto chip_center_x = [&](std::size_t i) {
    return chips.rects[i].x + chips.rects[i].w * 0.5F;
  };
  // The chip of `row` closest to `x`, or Close when no chips are shown.
  const auto nearest_chip = [&](float x, std::size_t row) -> std::string {
    std::string best = "close";
    float best_dist = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < chip_ids.size(); ++i) {
      const float dist = std::abs(chip_center_x(i) - x);
      if (chips.rows[i] == row && dist < best_dist) {
        best_dist = dist;
        best = chip_ids[i];
      }
    }
    return best;
  };

  for (std::size_t i = 0; i < chip_ids.size(); ++i) {
    const float cx = chip_center_x(i);
    const std::size_t chip_row = chips.rows[i];
    std::string down = chip_down_fallback;
    if (chip_row < chips.last_row) {
      down = nearest_chip(cx, chip_row + 1U);
    } else if (!restore_all) { // Every chip above Restore all leads to it.
      float nearest = 0.0F;
      for (std::size_t col = 0;
           col < m.columns && grid.visible_row_offset + col < grid.laid_out_cards.size(); ++col) {
        const float away = std::abs(card_center_x(col) - cx);
        if (col == 0U || away < nearest) {
          nearest = away;
          down = grid.laid_out_cards[grid.visible_row_offset + col].second;
        }
      }
    }
    links.push_back(FocusLink{
        .from = chip_ids[i],
        .up = chips_beside_close ? ""
              : chip_row > 0U    ? nearest_chip(cx, chip_row - 1U)
                                 : "close",
        .down = std::move(down),
        .left = chips_beside_close && i == 0U
                    ? "close"
                    : chip_ids[(i + chip_ids.size() - 1U) % chip_ids.size()],
        .right = chips_beside_close && i + 1U == chip_ids.size()
                     ? "close"
                     : chip_ids[(i + 1U) % chip_ids.size()],
    });
  }

  for (std::size_t i = 0; i < grid.laid_out_cards.size(); ++i) {
    const std::size_t idx = grid.laid_out_cards[i].first;
    const std::size_t col = idx % m.columns;
    FocusLink link{.from = grid.laid_out_cards[i].second};
    if (i < m.columns) {
      link.up = restore_all ? restore_id : nearest_chip(card_center_x(col), chips.last_row);
    } else {
      link.up = grid.laid_out_cards[i - m.columns].second;
    }
    if (i + m.columns < grid.laid_out_cards.size()) {
      link.down = grid.laid_out_cards[i + m.columns].second;
    } else if (idx / m.columns < grid.laid_out_cards.back().first / m.columns) {
      link.down = grid.laid_out_cards.back().second; // The last row is shorter.
    }
    if (col + 1U < m.columns && i + 1U < grid.laid_out_cards.size()) {
      link.right = grid.laid_out_cards[i + 1U].second;
    }
    if (col > 0U) {
      link.left = grid.laid_out_cards[i - 1U].second;
    }
    links.push_back(std::move(link));
  }

  f.result.initial_focus_id = !grid.first_visible_card.empty() ? grid.first_visible_card
                              : !first_card.empty()            ? first_card
                              : !first_chip.empty()            ? first_chip
                                                               : "close";
}

Rect layout_library(Frame& f) {
  if (f.form == FormFactor::Tv) {
    return layout_tv_library(f);
  }
  const UiState& state = f.state;
  const LibraryMetrics m = measure_library_metrics(f);
  const LibraryChipsLayout chips = layout_library_chips(f, m);

  const float below_chips = chips.show && !chips.inline_chips ? chips.bottom + m.grid_top_gap
                                                              : chips.header_bottom + m.section_gap;
  // Restore all stays above the hidden visuals while they scroll.
  const Rect restore_rect{m.content_x, below_chips, m.inner_w, m.chip_h};
  const bool restore_all = state.library_filter == LibraryFilter::Hidden && m.filtered_count > 0U &&
                           m.sheet.y + m.sheet.h >= below_chips + m.chip_h;
  const float grid_y = restore_all ? below_chips + m.chip_h + m.section_gap : below_chips;
  const float grid_h = std::max(0.0F, m.sheet.y + m.sheet.h - grid_y);
  const Rect grid_rect{m.content_x, grid_y, m.inner_w, grid_h};

  const std::size_t row_count = (m.filtered_count + m.columns - 1U) / m.columns;
  const float content_h =
      row_count > 0U ? static_cast<float>(row_count) * m.row_stride - m.row_gap + m.pad : 0.0F;
  const float max_scroll = std::max(0.0F, content_h - grid_h);
  const float raw_scroll =
      std::isfinite(state.library_scroll_offset) ? state.library_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  // Panel background and header (drawn before scrolled items for contrast checks and z-order).
  Rect panel_rect = m.sheet;
  if (m.sheet.h > 0.0F) {
    panel_rect = add_sheet_panel(f, "library_panel", m.sheet);
    add_sheet_header(f, m.sheet, m.pad, m.pad_top, chips.row_h, m.header_gap, m.title_style,
                     "library_header");
  }
  // With the chips between them, the title ends at its text and Close is read after the chips.
  std::optional<WidgetBox> inline_close;
  if (chips.inline_chips && chips.show) {
    inline_close = std::move(f.result.widgets.back());
    f.result.widgets.pop_back();
    WidgetBox& title = f.result.widgets.back();
    title.rect.w = chips.title_w;
    title.available_text_width_px = chips.title_w;
  }

  const std::vector<std::string> chip_ids = add_library_chips(f, m, chips);
  if (inline_close) {
    f.add(std::move(*inline_close));
  }

  const std::string restore_id = restore_all ? "library_restore_all" : "";
  if (restore_all) {
    f.add(sheet_button(f, restore_id, f.tr(words::kRestoreAll), restore_rect, TextStyle::Label,
                       f.theme.raised, m.chip_pad_x, m.chip_h * 0.5F, false, UiAction::UnhideAll));
  }

  // Virtualized grid: lay out only visible rows plus one row above and below.
  LibraryGridLayout grid;
  if (m.filtered_count > 0U && grid_h > 0.0F && m.row_stride > 0.0F && m.card_w > 0.0F) {
    grid = layout_library_grid(f, m, grid_rect, scroll, row_count);
  } else if (m.filtered_count == 0U && grid_h > 0.0F) {
    add_library_empty_state(f, m, grid_rect);
  }

  add_scroll_indicator(f, m.sheet, grid_rect, scroll, max_scroll);

  f.result.library_scroll = LibraryScrollInfo{
      .open = true,
      .panel_rect = panel_rect,
      .grid_rect = grid_rect,
      .chips_rect = chips.clip_rect,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .row_height = m.card_h,
      .row_stride = m.row_stride,
      .columns = m.columns,
      .chips_content_width = chips.content_w,
      .chips_scroll_offset = chips.scroll,
      .chips_max_scroll = chips.max_scroll,
      .filtered_count = m.filtered_count,
      .laid_out_cards = grid.laid_out_cards.size(),
  };

  link_library_focus(f, m, chips, chip_ids, restore_id, grid,
                     inline_close.has_value() ? ChipRow::BesideClose : ChipRow::Separate);
  return m.sheet;
}

// Names the capture the host reports, not an earlier choice: a launcher shortcut or a failed
// microphone changes the capture without one.
std::string listening_to_subtitle(const Frame& f) {
  const UiState& state = f.state;
  if (state.audio_permission_missing) {
    return std::string(f.tr(words::kNoMicrophoneAccess));
  }
  if (state.demo_mode) {
    return std::string(f.tr(words::kDemoBeat));
  }
  const SoundSource active = sound_source(state.audio_source_label);
  if (active == SoundSource::Microphone) {
    return std::string(f.tr(words::kMicrophone));
  }
  std::string_view device = f.tr(f.pointer() ? words::kSystemDefault : words::kThisDevice);
  if (f.pointer() && !state.output_device.empty()) {
    for (const AudioDeviceOption& opt : state.audio_output_devices) {
      if (opt.id == state.output_device) {
        device = opt.label;
        break;
      }
    }
  }
  if (active == SoundSource::DemoBeat) {
    return f.tr(words::kDeviceUsingDemo, {device});
  }
  if (active == SoundSource::AudioFile) {
    return f.tr(words::kDeviceUsingFile, {device});
  }
  if (active == SoundSource::System && !state.audio_status_banner.empty()) {
    return f.tr(words::kDeviceVisualizer, {device}); // The one fallback a host has words for.
  }
  return std::string(device);
}

struct SettingsMetrics {
  bool tv = false;
  bool compact = false;
  Rect sheet{};
  Rect column{};
  Rect content_rect{};
  TextStyle title_style = TextStyle::SheetTitle;
  TextStyle section_style = TextStyle::Section;
  TextStyle row_title_style = TextStyle::Body;
  TextStyle row_sub_style = TextStyle::Secondary;
  TextStyle btn_style = TextStyle::Label;
  TextStyle app_name_style = TextStyle::Name;
  TextStyle paragraph_style = TextStyle::Paragraph;
  TextStyle warning_style = TextStyle::Body;
  float pad = 0.0F;
  float pad_top = 0.0F;
  float header_h = 0.0F;
  float header_gap = 0.0F;
  float inner_w = 0.0F;
  float content_x = 0.0F;
  float content_y = 0.0F;
  float content_h = 0.0F;
  float min_d = 1.0F;
  float row_title_lh = 0.0F;
  float row_sub_lh = 0.0F;
  float section_top_gap = 0.0F;
  float section_bottom_gap = 0.0F;
  float row_pad_y = 0.0F;
  float divider_h = 1.0F;
  float btn_h = 0.0F;
  float btn_pad_x = 0.0F;
  float control_gap = 0.0F;
  float switch_w = 0.0F;
  float switch_h = 0.0F;
  float switch_knob = 0.0F;
  float slider_track_h = 0.0F;
  float slider_knob_d = 0.0F;
  float slider_hit_h = 0.0F;
  float logo_size = 0.0F;
  float logo_inset = 0.0F;
  float app_text_x = 0.0F;

  [[nodiscard]] float button_row_text_w(float button_w) const {
    return std::max(0.0F, inner_w - (button_w > 0.0F ? button_w + control_gap : 0.0F));
  }

  [[nodiscard]] float switch_row_text_w() const {
    return std::max(0.0F, inner_w - switch_w - control_gap);
  }

  // Wraps to two lines at most, so larger text is never cut mid-sentence.
  [[nodiscard]] std::vector<std::string> wrap_subtitle(const Frame& f, std::string_view text,
                                                       float width) const {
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
  }
};

enum class ItemKind : std::uint8_t {
  Section,
  ButtonRow,
  SwitchRow,
  BassSlider,
  FrameLimit, // The title and explanation above one button per choice.
  Divider,
  AppName,   // The logo, the name, and the version.
  Paragraph, // `sub_lines`
};

enum class ParagraphTone : std::uint8_t { Secondary, Primary };

struct Item {
  ItemKind kind = ItemKind::Divider;
  std::string_view id{};
  std::string_view title{};
  std::string subtitle{};
  std::string_view button_label{};
  std::optional<UiAction> action{};
  UiActionArgs action_args{};
  bool toggled = false;
  bool accent_button = false;
  TextStyle text_style = TextStyle::Paragraph;
  ParagraphTone paragraph_tone = ParagraphTone::Secondary;
  float height = 0.0F;
  float button_w = 0.0F;
  float btn_density = 1.0F;
  float label_density = 1.0F;
  float sub_density = 1.0F;
  std::vector<std::string> sub_lines{};
};

SettingsMetrics measure_settings_metrics(const Frame& f) {
  SettingsMetrics m;
  m.tv = f.form == FormFactor::Tv;
  m.compact = is_short(f);
  m.sheet = sheet_area(f);
  m.column = sheet_column(f, m.sheet);
  m.title_style = header_style(f);
  m.section_style = m.tv ? TextStyle::TvRowTitle : TextStyle::Section;
  m.row_title_style = m.tv ? TextStyle::TvButton : TextStyle::Body;
  m.row_sub_style = m.tv ? TextStyle::TvCardName : TextStyle::Secondary;
  m.btn_style = m.tv ? TextStyle::TvButton : TextStyle::Label;
  m.app_name_style = m.tv ? TextStyle::TvRowTitle : TextStyle::Name;
  m.paragraph_style = m.tv ? TextStyle::TvAuthor : TextStyle::Paragraph;
  m.warning_style = m.tv ? TextStyle::TvButton : TextStyle::Body;

  m.pad = f.px(f.width_dp < 380.0F ? 14.0F : 16.0F);
  m.pad_top = header_pad(f, m.pad);
  m.header_h = std::max(f.px(48.0F), f.line(m.title_style));
  m.header_gap = f.px(m.compact ? 4.0F : 8.0F);
  // Leave room for both the scroll indicator and a switch row's expanded focus outline.
  const float right_pad = m.tv ? m.pad : f.px(20.0F);
  m.inner_w = std::max(0.0F, m.column.w - m.pad - right_pad);
  m.content_x = m.column.x + m.pad;
  m.content_y = m.sheet.y + m.pad_top + m.header_h + m.header_gap;
  m.content_h = std::max(0.0F, m.sheet.y + m.sheet.h - m.content_y);
  m.content_rect = {m.sheet.x, m.content_y, m.sheet.w, m.content_h};

  m.min_d = std::min(f.dp, f.text) * 0.72F;
  m.row_title_lh = f.line(m.row_title_style);
  m.row_sub_lh = f.line(m.row_sub_style);
  m.section_top_gap = f.px(20.0F);
  m.section_bottom_gap = f.px(8.0F);
  m.row_pad_y = f.px(m.compact ? 4.0F : 10.0F);
  m.divider_h = std::max(1.0F, f.px(1.0F));
  m.btn_h = std::max(f.px(48.0F), f.line(m.btn_style) + f.px(14.0F));
  m.btn_pad_x = f.px(16.0F);
  m.control_gap = f.px(12.0F);
  m.switch_w = f.px(52.0F);
  m.switch_h = f.px(30.0F);
  m.switch_knob = f.px(24.0F);
  m.slider_track_h = f.px(6.0F);
  m.slider_knob_d = f.px(20.0F);
  m.slider_hit_h = f.px(48.0F);
  m.logo_size = f.px(56.0F);
  m.logo_inset = m.logo_size * 0.22F; // The logo has a clear margin around it.
  m.app_text_x = m.logo_size - 2.0F * m.logo_inset + m.control_gap;
  return m;
}

void push_divider(std::vector<Item>& items, const SettingsMetrics& m) {
  items.push_back(Item{.kind = ItemKind::Divider, .height = m.divider_h});
}

void push_section(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items,
                  std::string_view id, std::string_view title) {
  if (m.compact) { // Rows matter more than headers here: only a divider between sections.
    push_divider(items, m);
    return;
  }
  Item item{.kind = ItemKind::Section, .id = id, .title = title};
  item.label_density = fit_density(m.section_style, title, m.inner_w, f.text, m.min_d);
  item.height =
      m.section_top_gap + line_height(m.section_style, item.label_density) + m.section_bottom_gap;
  items.push_back(std::move(item));
}

enum class ButtonTone : std::uint8_t { Standard, Accent };
enum class SubtitleFit : std::uint8_t { Wrap, SingleLine };

// Without a `btn` the row only tells: an action that has nothing to act on has no button, and
// the subtitle says why.
void push_button_row(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items,
                     std::string_view id, std::string_view title, std::string sub,
                     std::string_view btn, std::optional<UiAction> action,
                     UiActionArgs action_args = {}, ButtonTone tone = ButtonTone::Standard,
                     SubtitleFit subtitle_fit = SubtitleFit::Wrap) {
  Item item{.kind = ItemKind::ButtonRow,
            .id = id,
            .title = title,
            .subtitle = std::move(sub),
            .button_label = btn,
            .action = action,
            .action_args = std::move(action_args),
            .accent_button = tone == ButtonTone::Accent};
  if (!btn.empty()) {
    const float max_btn_w = std::min(m.inner_w * 0.48F, f.px(160.0F));
    item.btn_density = fit_density(m.btn_style, btn, std::max(0.0F, max_btn_w - 2.0F * m.btn_pad_x),
                                   f.text, m.min_d);
    const float natural_btn_w =
        std::ceil(measure_text(m.btn_style, btn, item.btn_density)) + 2.0F * m.btn_pad_x;
    item.button_w = std::clamp(natural_btn_w, f.px(48.0F), std::max(f.px(48.0F), max_btn_w));
  }
  const float text_w = m.button_row_text_w(item.button_w);
  item.label_density = fit_density(m.row_title_style, title, text_w, f.text, m.min_d);
  item.sub_density = f.text;
  if (subtitle_fit == SubtitleFit::SingleLine) { // One line, shrunk rather than cut.
    item.sub_density = fit_density(m.row_sub_style, item.subtitle, text_w, f.text, m.min_d);
    item.sub_lines = {item.subtitle};
  } else {
    item.sub_lines = m.wrap_subtitle(f, item.subtitle, text_w);
  }
  const float text_h = line_height(m.row_title_style, item.label_density) +
                       static_cast<float>(item.sub_lines.size()) * m.row_sub_lh;
  item.height = std::max({f.px(56.0F), m.btn_h + 2.0F * m.row_pad_y, text_h + 2.0F * m.row_pad_y});
  items.push_back(std::move(item));
}

void push_switch_row(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items,
                     std::string_view id, std::string_view title, std::string sub, bool on,
                     UiAction action, SubtitleFit subtitle_fit = SubtitleFit::Wrap) {
  Item item{.kind = ItemKind::SwitchRow,
            .id = id,
            .title = title,
            .subtitle = std::move(sub),
            .action = action,
            .toggled = on};
  const float text_w = m.switch_row_text_w();
  item.label_density = fit_density(m.row_title_style, title, text_w, f.text, m.min_d);
  if (subtitle_fit == SubtitleFit::SingleLine) { // A live readout: one line, shrunk to fit.
    item.sub_density = !item.subtitle.empty()
                           ? fit_density(m.row_sub_style, item.subtitle, text_w, f.text, m.min_d)
                           : f.text;
    if (!item.subtitle.empty()) {
      item.sub_lines = {item.subtitle};
    }
  } else {
    item.sub_density = f.text;
    item.sub_lines = m.wrap_subtitle(f, item.subtitle, text_w);
  }
  const float text_h =
      line_height(m.row_title_style, item.label_density) +
      static_cast<float>(item.sub_lines.size()) * line_height(m.row_sub_style, item.sub_density);
  item.height =
      std::max({f.px(56.0F), m.switch_h + 2.0F * m.row_pad_y, text_h + 2.0F * m.row_pad_y});
  items.push_back(std::move(item));
}

void push_bass_slider(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items,
                      std::string bass_value) {
  Item item{.kind = ItemKind::BassSlider,
            .id = "settings_bass_slider",
            .title = f.tr(words::kBass),
            .subtitle = std::move(bass_value)};
  const float val_w = std::ceil(measure_text(m.row_sub_style, item.subtitle, f.text));
  const float title_w = std::max(0.0F, m.inner_w - val_w - m.control_gap);
  item.label_density = fit_density(m.row_title_style, item.title, title_w, f.text, m.min_d);
  const float top_h = std::max(line_height(m.row_title_style, item.label_density), m.row_sub_lh);
  item.height = m.row_pad_y + top_h + m.slider_hit_h;
  items.push_back(std::move(item));
}

void push_frame_limit(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items) {
  Item item{.kind = ItemKind::FrameLimit,
            .id = "settings_frame_limit",
            .title = f.tr(words::kFrameLimit)};
  item.label_density = fit_density(m.row_title_style, item.title, m.inner_w, f.text, m.min_d);
  item.sub_density = f.text;
  item.sub_lines = m.wrap_subtitle(f, f.tr(words::kFrameLimitAbout), m.inner_w);
  item.height = m.row_pad_y + line_height(m.row_title_style, item.label_density) +
                static_cast<float>(item.sub_lines.size()) * m.row_sub_lh + f.px(8.0F) + m.btn_h +
                m.row_pad_y;
  items.push_back(std::move(item));
}

// `title` holds the whole text for screen readers.
void push_paragraph(const Frame& f, const SettingsMetrics& m, std::vector<Item>& items,
                    std::string_view id, std::string_view text, TextStyle style,
                    ParagraphTone tone = ParagraphTone::Secondary) {
  Item item{.kind = ItemKind::Paragraph,
            .id = id,
            .title = text,
            .text_style = style,
            .paragraph_tone = tone};
  item.sub_lines = wrap_lines(style, text, m.inner_w, f.text);
  item.height = static_cast<float>(item.sub_lines.size()) * f.line(style) + 2.0F * m.row_pad_y;
  items.push_back(std::move(item));
}

std::vector<Item> build_about_items(const Frame& f, const SettingsMetrics& m,
                                    std::string_view version,
                                    std::deque<std::string>& license_ids) {
  const UiState& state = f.state;
  std::vector<Item> items;
  items.reserve(24);

  Item app{.kind = ItemKind::AppName, .subtitle = std::string(version)};
  app.sub_lines = wrap_lines(m.row_sub_style, app.subtitle, m.inner_w - m.app_text_x, f.text);
  app.height = std::max(m.logo_size, f.line(m.app_name_style) +
                                         static_cast<float>(app.sub_lines.size()) * m.row_sub_lh) +
               2.0F * m.row_pad_y;
  items.push_back(std::move(app));
  push_paragraph(f, m, items, "about_copyright", f.tr(words::kCopyright), m.paragraph_style);
  push_divider(items, m);
  push_button_row(f, m, items, "about_source", f.tr(words::kSourceCode),
                  std::string(kSourceUrl.substr(8)), f.tr(words::kOpen), UiAction::OpenSourceCode,
                  {}, ButtonTone::Standard, SubtitleFit::SingleLine);
  push_divider(items, m);
  push_button_row(f, m, items, "about_privacy", f.tr(words::kPrivacyPolicy),
                  std::string(kPrivacyPolicyUrl.substr(8)), f.tr(words::kOpen),
                  UiAction::OpenPrivacyPolicy, {}, ButtonTone::Standard, SubtitleFit::SingleLine);

  push_section(f, m, items, "about_section_flashing", f.tr(words::kFlashingImages));
  push_paragraph(f, m, items, "about_warning", f.tr(words::kFlashingWarning), m.warning_style,
                 ParagraphTone::Primary);

  if (state.app_info != nullptr && !state.app_info->licenses.empty()) {
    push_section(f, m, items, "about_section_licenses", f.tr(words::kLicenses));
    for (std::size_t i = 0; i < state.app_info->licenses.size(); ++i) {
      const AppInfo::License& license = state.app_info->licenses[i];
      if (i > 0U) {
        push_divider(items, m);
      }
      const bool found = license.text != nullptr;
      push_button_row(f, m, items, license_ids.emplace_back(license_row_id(i)), f.tr(license.title),
                      std::string(f.tr(found ? license.about : words::kLicenseMissing)),
                      found ? f.tr(words::kRead) : "", UiAction::OpenScreen,
                      {.screen = UiScreen::License, .license = i});
    }
  }
  return items;
}

std::vector<Item> build_settings_items(const Frame& f, const SettingsMetrics& m,
                                       std::string_view version, int bass_pct) {
  const UiState& state = f.state;
  const std::string listening_sub = listening_to_subtitle(f);
  const std::string_view listening_btn =
      f.tr(state.audio_permission_missing ? words::kAllow : words::kChange);
  const std::string mood_sub = f.tr(words::kPoolEvery, {pool_label(state.pool, state.language),
                                                        pace_label(state.interval_seconds)});
  const std::string hidden_sub = state.hidden_count == 0U
                                     ? std::string(f.tr(words::kNoneHidden))
                                     : words::kHiddenCount.in(state.language, state.hidden_count);
  const std::string perf_sub = format_performance_line(state);
  const std::string bass_value = std::to_string(bass_pct) + "%";

  std::vector<Item> items;
  items.reserve(24);

  push_section(f, m, items, "settings_section_sound", f.tr(words::kSound));
  push_button_row(
      f, m, items, "settings_listening", f.tr(words::kListeningTo), listening_sub, listening_btn,
      state.audio_permission_missing ? UiAction::AllowAudioAccess : UiAction::OpenScreen,
      {.screen = UiScreen::SoundSource},
      state.audio_permission_missing ? ButtonTone::Accent : ButtonTone::Standard);
  push_divider(items, m);
  push_bass_slider(f, m, items, bass_value);

  push_section(f, m, items, "settings_section_playback", f.tr(words::kPlayback));
  push_button_row(f, m, items, "settings_mood", f.tr(words::kWhatPlaysNext), mood_sub,
                  f.tr(words::kChange), UiAction::OpenScreen, {.screen = UiScreen::Mood});
  push_divider(items, m);
  push_switch_row(f, m, items, "settings_skip_flashing", f.tr(words::kSkipFlashing),
                  std::string(f.tr(words::kSkipFlashingAbout)), state.skip_flashing,
                  UiAction::ToggleSkipFlashing);
  push_divider(items, m);
  push_switch_row(f, m, items, "settings_keep_clean", f.tr(words::kKeepClean),
                  std::string(f.tr(words::kKeepCleanAbout)), state.keep_screen_clean,
                  UiAction::ToggleKeepScreenClean);

  push_section(f, m, items, "settings_section_visuals", f.tr(words::kYourVisuals));
  push_button_row(f, m, items, "settings_add_visuals", f.tr(words::kAddVisuals),
                  std::string(f.tr(state.import_supported ? words::kAddVisualsAbout
                                                          : words::kAddVisualsNoOpenGl)),
                  state.import_supported ? f.tr(words::kAdd) : "", UiAction::ImportVisuals);
  push_divider(items, m);
  const bool can_export = state.exportable_count > 0U;
  push_button_row(f, m, items, "settings_export_liked", f.tr(words::kExportLiked),
                  std::string(f.tr(can_export                ? words::kExportLikedAbout
                                   : state.liked_count == 0U ? words::kNothingLiked
                                                             : words::kBuiltInNoFile)),
                  can_export ? f.tr(words::kExport) : "", UiAction::ExportLiked);
  if (m.tv) { // Elsewhere the library lists them.
    push_divider(items, m);
    push_button_row(f, m, items, "settings_restore_hidden", f.tr(words::kHiddenVisuals), hidden_sub,
                    state.hidden_count > 0U ? f.tr(words::kRestoreAll) : "", UiAction::UnhideAll);
  }

  push_section(f, m, items, "settings_section_advanced", f.tr(words::kAdvanced));
  push_switch_row(f, m, items, "settings_performance", f.tr(words::kPerformance), perf_sub,
                  state.show_performance, UiAction::ToggleShowPerformance, SubtitleFit::SingleLine);
  push_divider(items, m);
  if (state.vsync) {
    if (state.vsync_refused) {
      push_button_row(
          f, m, items, "settings_vsync", f.tr(words::kVsync),
          std::string(f.tr(*state.vsync ? words::kVsyncStuckOn : words::kVsyncStuckOff)), "",
          std::nullopt);
    } else {
      push_switch_row(f, m, items, "settings_vsync", f.tr(words::kVsync),
                      std::string(f.tr(words::kVsyncAbout)), *state.vsync, UiAction::ToggleVsync);
    }
    push_divider(items, m);
  }
  push_frame_limit(f, m, items);
  push_divider(items, m);
  push_button_row(f, m, items, "settings_about", f.tr(words::kAbout), std::string(version),
                  f.tr(words::kOpen), UiAction::OpenScreen, {.screen = UiScreen::About});
  return items;
}

void add_app_name(Frame& f, const SettingsMetrics& m, const Item& item, float y) {
  const float name_h = f.line(m.app_name_style);
  const float text_h = name_h + static_cast<float>(item.sub_lines.size()) * m.row_sub_lh;
  const float text_x = m.content_x + m.app_text_x;
  const float text_w = std::max(0.0F, m.inner_w - m.app_text_x);
  float text_y = y + (item.height - text_h) * 0.5F;
  WidgetBox logo = icon_box("about_logo", IconId::Logo,
                            {m.content_x - m.logo_inset, y + (item.height - m.logo_size) * 0.5F,
                             m.logo_size, m.logo_size},
                            f.theme.ink, m.logo_size);
  logo.clip_rect = m.content_rect;
  f.add(std::move(logo));
  WidgetBox name = text_box("about_name", "Spectrae", {text_x, text_y, text_w, name_h}, f.theme.ink,
                            m.app_name_style, f.text);
  name.clip_rect = m.content_rect;
  f.add(std::move(name));
  text_y += name_h;
  add_text_lines(f, "about_version", item.subtitle, item.sub_lines, text_x, text_y, text_w,
                 f.theme.ink_secondary, m.row_sub_style, m.content_rect);
}

void add_button_row(Frame& f, const SettingsMetrics& m, const Item& item, float y,
                    FocusRows& rows) {
  const float text_w = m.button_row_text_w(item.button_w);
  const float title_h = line_height(m.row_title_style, item.label_density);
  const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * m.row_sub_lh;
  const float text_y = y + (item.height - text_h) * 0.5F;
  WidgetBox title =
      text_box(std::string(item.id) + "_title", item.title, {m.content_x, text_y, text_w, title_h},
               f.theme.ink, m.row_title_style, item.label_density);
  title.clip_rect = m.content_rect;
  f.add(std::move(title));
  add_subtitle_lines(f, item.id, item.sub_lines, m.content_x, text_y + title_h, text_w,
                     m.row_sub_lh, m.row_sub_style, item.sub_density, m.content_rect);
  if (item.button_label.empty()) {
    return;
  }

  const Rect btn_rect{m.content_x + m.inner_w - item.button_w, y + (item.height - m.btn_h) * 0.5F,
                      item.button_w, m.btn_h};
  const ColorRgba bg = item.accent_button ? f.theme.accent : f.theme.raised;
  const ColorRgba fg = item.accent_button ? f.theme.ink_on_accent : f.theme.ink;
  WidgetBox btn = text_box(std::string(item.id), item.button_label, btn_rect, fg, m.btn_style,
                           item.btn_density, true);
  btn.accessible_label = std::string(item.title);
  if (!item.subtitle.empty()) {
    btn.accessible_label += ", " + std::string(item.subtitle);
  }
  btn.accessible_label += ", " + std::string(item.button_label);
  btn.bg_rgba = bg;
  btn.corner_radius = m.btn_h * 0.5F;
  btn.passive = false;
  btn.focusable = true;
  btn.touch_target = true;
  btn.focus_fill = true;
  btn.clip_rect = m.content_rect;
  btn.action = item.action;
  btn.action_args = item.action_args;
  f.add(std::move(btn));
  rows.push_back({std::string(item.id)});
}

void add_switch_row(Frame& f, const SettingsMetrics& m, const Item& item, float y,
                    FocusRows& rows) {
  const float text_w = m.switch_row_text_w();
  const float title_h = line_height(m.row_title_style, item.label_density);
  const float sub_h = line_height(m.row_sub_style, item.sub_density);
  const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * sub_h;
  const float text_y = y + (item.height - text_h) * 0.5F;
  WidgetBox target = button_box(
      std::string(item.id), f.tr(item.toggled ? words::kSwitchOn : words::kSwitchOff, {item.title}),
      {m.content_x, y, m.inner_w, item.height}, f.theme.ink, f.px(f.theme.radius_card));
  if (!item.subtitle.empty()) {
    target.accessible_label += ", " + std::string(item.subtitle);
  }
  target.active = item.toggled;
  target.focus_pad_dp = kRowFocusPadDp;
  target.clip_rect = m.content_rect;
  target.action = item.action;
  target.action_args = item.action_args;
  f.add(std::move(target));

  WidgetBox title =
      text_box(std::string(item.id) + "_title", item.title, {m.content_x, text_y, text_w, title_h},
               f.theme.ink, m.row_title_style, item.label_density);
  title.clip_rect = m.content_rect;
  title.focus_owner = std::string(item.id);
  f.add(std::move(title));
  add_subtitle_lines(f, item.id, item.sub_lines, m.content_x, text_y + title_h, text_w, sub_h,
                     m.row_sub_style, item.sub_density, m.content_rect);

  const float track_x = m.content_x + m.inner_w - m.switch_w;
  const float track_y = y + (item.height - m.switch_h) * 0.5F;
  WidgetBox track =
      fill_box(std::string(item.id) + "_track", {track_x, track_y, m.switch_w, m.switch_h},
               item.toggled ? f.theme.accent : f.theme.raised, m.switch_h * 0.5F);
  track.passive = true;
  track.clip_rect = m.content_rect;
  track.focus_owner = std::string(item.id);
  f.add(std::move(track));
  const float knob_pad = (m.switch_h - m.switch_knob) * 0.5F;
  const float knob_x =
      item.toggled ? track_x + m.switch_w - knob_pad - m.switch_knob : track_x + knob_pad;
  WidgetBox knob = fill_box(std::string(item.id) + "_knob",
                            {knob_x, track_y + knob_pad, m.switch_knob, m.switch_knob}, f.theme.ink,
                            m.switch_knob * 0.5F);
  knob.passive = true;
  knob.clip_rect = m.content_rect;
  knob.focus_owner = std::string(item.id);
  f.add(std::move(knob));
  rows.push_back({std::string(item.id)});
}

void add_bass_slider(Frame& f, const SettingsMetrics& m, const Item& item, float y, int bass_pct,
                     Rect& bass_slider_rect, FocusRows& rows) {
  const float val_w = std::ceil(measure_text(m.row_sub_style, item.subtitle, f.text));
  const float title_w = std::max(0.0F, m.inner_w - val_w - m.control_gap);
  const float title_h = line_height(m.row_title_style, item.label_density);
  const float top_h = std::max(title_h, m.row_sub_lh);
  WidgetBox title =
      text_box("settings_bass_title", item.title, {m.content_x, y + m.row_pad_y, title_w, top_h},
               f.theme.ink, m.row_title_style, item.label_density);
  title.clip_rect = m.content_rect;
  f.add(std::move(title));
  WidgetBox val = text_box("settings_bass_value", item.subtitle,
                           {m.content_x + m.inner_w - val_w, y + m.row_pad_y, val_w, top_h},
                           f.theme.ink_secondary, m.row_sub_style, f.text, true);
  val.clip_rect = m.content_rect;
  f.add(std::move(val));

  bass_slider_rect = {m.content_x, y + m.row_pad_y + top_h, m.inner_w, m.slider_hit_h};
  WidgetBox slider =
      button_box("settings_bass_slider", f.tr(words::kBassPercent, {std::to_string(bass_pct)}),
                 bass_slider_rect, f.theme.ink, f.px(f.theme.radius_card));
  slider.focus_pad_dp = kRowFocusPadDp;
  // The title sits right above: the fill and its outline stay inside the slider to clear it.
  const float inset = f.px(f.theme.focus_ring_gap + f.theme.focus_ring_width);
  slider.focus_rect = Rect{bass_slider_rect.x, bass_slider_rect.y + inset, bass_slider_rect.w,
                           bass_slider_rect.h - 2.0F * inset};
  slider.clip_rect = m.content_rect;
  f.add(std::move(slider));

  const float frac =
      static_cast<float>(bass_pct - core::kMinBassReactionPercent) /
      static_cast<float>(core::kMaxBassReactionPercent - core::kMinBassReactionPercent);
  const float track_pad_x = m.slider_knob_d * 0.5F;
  const float track_x = bass_slider_rect.x + track_pad_x;
  const float track_w = std::max(0.0F, bass_slider_rect.w - 2.0F * track_pad_x);
  const float track_y = bass_slider_rect.y + (bass_slider_rect.h - m.slider_track_h) * 0.5F;
  WidgetBox track = fill_box("settings_bass_track", {track_x, track_y, track_w, m.slider_track_h},
                             f.theme.raised, m.slider_track_h * 0.5F);
  track.passive = true;
  track.clip_rect = m.content_rect;
  track.focus_owner = "settings_bass_slider";
  f.add(std::move(track));
  const float fill_w = std::clamp(frac, 0.0F, 1.0F) * track_w;
  if (fill_w > 0.0F) {
    WidgetBox fill = fill_box("settings_bass_fill", {track_x, track_y, fill_w, m.slider_track_h},
                              f.theme.accent, m.slider_track_h * 0.5F);
    fill.passive = true;
    fill.clip_rect = m.content_rect;
    fill.focus_owner = "settings_bass_slider";
    f.add(std::move(fill));
  }
  const float knob_x = track_x + fill_w - m.slider_knob_d * 0.5F;
  const float knob_y = bass_slider_rect.y + (bass_slider_rect.h - m.slider_knob_d) * 0.5F;
  WidgetBox knob =
      fill_box("settings_bass_knob", {knob_x, knob_y, m.slider_knob_d, m.slider_knob_d},
               f.theme.ink, m.slider_knob_d * 0.5F);
  knob.passive = true;
  knob.clip_rect = m.content_rect;
  knob.focus_owner = "settings_bass_slider";
  knob.focus_bg_rgba = f.theme.ink_on_light;
  f.add(std::move(knob));
  rows.push_back({"settings_bass_slider"});
}

void add_frame_limit(Frame& f, const SettingsMetrics& m, const Item& item, float y,
                     FocusRows& rows) {
  const float title_h = line_height(m.row_title_style, item.label_density);
  const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * m.row_sub_lh;
  WidgetBox title = text_box(std::string(item.id) + "_title", item.title,
                             {m.content_x, y + m.row_pad_y, m.inner_w, title_h}, f.theme.ink,
                             m.row_title_style, item.label_density);
  title.clip_rect = m.content_rect;
  f.add(std::move(title));
  add_subtitle_lines(f, item.id, item.sub_lines, m.content_x, y + m.row_pad_y + title_h, m.inner_w,
                     m.row_sub_lh, m.row_sub_style, item.sub_density, m.content_rect);

  const float radius = f.px(f.theme.radius_card);
  const Rect track_rect{m.content_x, y + m.row_pad_y + text_h + f.px(8.0F), m.inner_w, m.btn_h};
  WidgetBox track = fill_box(std::string(item.id) + "_track", track_rect, f.theme.raised, radius);
  track.passive = true;
  track.clip_rect = m.content_rect;
  f.add(std::move(track));
  // Each button is as wide as its label needs, so the gaps are even and, where the labels do
  // not fit, all of them shrink by the same amount.
  const float choice_pad = f.px(4.0F);
  const float count = static_cast<float>(kFrameLimitChoices.size());
  float labels_w = 0.0F;
  for (const FrameLimitChoice& spec : kFrameLimitChoices) {
    labels_w += measure_text(m.btn_style, f.tr(spec.label), f.text);
  }
  const float room = std::max(0.0F, m.inner_w - 2.0F * choice_pad * count);
  const float shrink = std::min(1.0F, room / labels_w);
  const float spare = std::max(0.0F, room - labels_w) / count;
  float choice_x = m.content_x;
  std::vector<std::string> focus_row;
  for (const FrameLimitChoice& spec : kFrameLimitChoices) {
    const float choice_w =
        measure_text(m.btn_style, f.tr(spec.label), f.text) * shrink + 2.0F * choice_pad + spare;
    WidgetBox button = sheet_button(
        f, std::string(spec.id), f.tr(spec.label), {choice_x, track_rect.y, choice_w, m.btn_h},
        m.btn_style, ColorRgba{0, 0, 0, 0}, choice_pad, radius, f.state.frame_limit_fps == spec.fps,
        UiAction::SetFrameLimit, {.fps = spec.fps});
    choice_x += choice_w;
    button.accessible_label = f.tr(words::kFrameLimitChoice, {f.tr(spec.label)});
    button.clip_rect = m.content_rect;
    f.add(std::move(button));
    focus_row.emplace_back(spec.id);
  }
  rows.push_back(std::move(focus_row));
}

void add_settings_item(Frame& f, const SettingsMetrics& m, const Item& item, std::size_t index,
                       float y, int bass_pct, Rect& bass_slider_rect, FocusRows& rows) {
  switch (item.kind) {
  case ItemKind::Divider: {
    WidgetBox div = fill_box("settings_divider_" + std::to_string(index),
                             {m.content_x, y, m.inner_w, item.height}, f.theme.line, 0.0F);
    div.passive = true;
    div.clip_rect = m.content_rect;
    f.add(std::move(div));
    return;
  }
  case ItemKind::Section: {
    const float text_h = line_height(m.section_style, item.label_density);
    WidgetBox hdr = text_box(std::string(item.id), item.title,
                             {m.content_x, y + m.section_top_gap, m.inner_w, text_h}, f.theme.ink,
                             m.section_style, item.label_density);
    hdr.clip_rect = m.content_rect;
    f.add(std::move(hdr));
    return;
  }
  case ItemKind::AppName:
    add_app_name(f, m, item, y);
    return;
  case ItemKind::Paragraph: {
    const ColorRgba color =
        item.paragraph_tone == ParagraphTone::Primary ? f.theme.ink : f.theme.ink_secondary;
    add_text_lines(f, item.id, item.title, item.sub_lines, m.content_x, y + m.row_pad_y, m.inner_w,
                   color, item.text_style, m.content_rect);
    return;
  }
  case ItemKind::ButtonRow:
    add_button_row(f, m, item, y, rows);
    return;
  case ItemKind::SwitchRow:
    add_switch_row(f, m, item, y, rows);
    return;
  case ItemKind::BassSlider:
    add_bass_slider(f, m, item, y, bass_pct, bass_slider_rect, rows);
    return;
  case ItemKind::FrameLimit:
    add_frame_limit(f, m, item, y, rows);
    return;
  }
}

// Settings, and About, which has the same kind of rows.
Rect layout_settings(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const SettingsMetrics m = measure_settings_metrics(f);
  const int bass_pct = std::clamp(state.bass_reaction_percent, core::kMinBassReactionPercent,
                                  core::kMaxBassReactionPercent);
  const std::string version = state.app_info != nullptr && !state.app_info->version.empty()
                                  ? f.tr(words::kVersion, {state.app_info->version})
                                  : std::string(f.tr(words::kVersionUnknown));

  std::deque<std::string> license_ids; // Item::id points into it.
  const std::vector<Item> items = state.screen == UiScreen::About
                                      ? build_about_items(f, m, version, license_ids)
                                      : build_settings_items(f, m, version, bass_pct);

  float total_h = m.pad;
  for (const Item& item : items) {
    total_h += item.height;
  }
  const float max_scroll = std::max(0.0F, total_h - m.content_h);
  const float wanted =
      state.screen == UiScreen::About ? state.about_scroll_offset : state.settings_scroll_offset;
  const float raw_scroll = std::isfinite(wanted) ? wanted : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  Rect panel_rect = m.sheet;
  if (m.sheet.h > 0.0F) {
    panel_rect = add_sheet_chrome(f, "settings_panel", m.sheet, m.pad, m.pad_top, m.header_h,
                                  f.px(10.0F), m.title_style);
  }

  rows.push_back({"close"});
  Rect bass_slider_rect{};
  float y = m.content_y - scroll;
  for (std::size_t i = 0; i < items.size(); ++i) {
    add_settings_item(f, m, items[i], i, y, bass_pct, bass_slider_rect, rows);
    y += items[i].height;
  }

  add_scroll_indicator(f, m.column, m.content_rect, scroll, max_scroll);

  f.result.settings_scroll = SettingsScrollInfo{
      .open = true,
      .title = sheet_title(state),
      .panel_rect = panel_rect,
      .content_rect = m.content_rect,
      .bass_slider_rect = bass_slider_rect,
      .content_height = total_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = m.row_title_lh + m.row_sub_lh + 2.0F * m.row_pad_y,
  };
  f.result.initial_focus_id =
      state.screen == UiScreen::About ? "about_source" : "settings_listening";
  return m.sheet;
}

struct SoundOption {
  std::string id;
  std::string title;
  std::string subtitle;
  UiAction action = UiAction::SelectAudioSource;
  UiActionArgs action_args{};
  bool selected = false;
};

std::vector<SoundOption> sound_options(const Frame& f) {
  const UiState& state = f.state;
  const bool microphone =
      !state.demo_mode && sound_source(state.audio_source_label) == SoundSource::Microphone;
  const bool device = !state.demo_mode && !microphone;
  std::vector<SoundOption> options;
  if (f.pointer()) {
    options.push_back({
        .id = "sound_device_0",
        .title = std::string(f.tr(words::kSystemDefault)),
        .subtitle = std::string(f.tr(words::kSystemDefaultAbout)),
        .action = UiAction::SelectAudioSource,
        .selected = device && state.output_device.empty(),
    });
    for (std::size_t i = 0; i < state.audio_output_devices.size(); ++i) {
      const AudioDeviceOption& dev = state.audio_output_devices[i];
      options.push_back({
          .id = "sound_device_" + std::to_string(i + 1U),
          .title = dev.label,
          .subtitle = std::string(f.tr(words::kOutputDevice)),
          .action = UiAction::SelectAudioSource,
          .action_args = {.output_device = dev.id},
          .selected = device && state.output_device == dev.id,
      });
    }
  } else {
    options.push_back({
        .id = "sound_device_0",
        .title = std::string(f.tr(words::kThisDevice)),
        .subtitle = std::string(f.tr(words::kThisDeviceAbout)),
        .action = UiAction::SelectAudioSource,
        .selected = device,
    });
  }
  if (state.microphone_supported) {
    options.push_back({
        .id = "sound_microphone",
        .title = std::string(f.tr(words::kMicrophone)),
        .subtitle = std::string(f.tr(words::kMicrophoneAbout)),
        .action = UiAction::UseMicrophone,
        .selected = microphone,
    });
  }
  options.push_back({
      .id = "sound_demo_beat",
      .title = std::string(f.tr(words::kDemoBeat)),
      .subtitle = std::string(f.tr(words::kDemoBeatAbout)),
      .action = UiAction::StartDemoBeat,
      .selected = state.demo_mode,
  });
  return options;
}

Rect layout_sound_source(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect area = sheet_area(f);
  const float pad = f.px(16.0F);
  const float pad_top = is_drawer(f) ? header_pad(f, pad) : pad;
  const float row_gap = f.px(10.0F);
  const TextStyle title_style = header_style(f);
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const Rect column = sheet_column(f, area);
  const float inner_w = std::max(0.0F, column.w - 2.0F * pad);
  const float row_pad_x = f.px(16.0F);
  const float row_pad_y = f.px(10.0F);
  const float text_w = std::max(0.0F, inner_w - 2.0F * row_pad_x);
  const float min_d = std::min(f.dp, f.text) * 0.72F;

  const std::vector<SoundOption> options = sound_options(f);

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

  const float height = std::min(area.h, pad_top + pad + header_h + row_gap + rows_h);
  const Rect sheet{area.x, area.y + area.h - height, area.w, height};
  // The list runs to the sheet's lower edge, so a row cut there shows that more follow.
  const float list_y = sheet.y + pad_top + header_h + row_gap;
  const Rect list_clip{sheet.x, list_y, sheet.w, std::max(0.0F, sheet.y + sheet.h - list_y)};
  const float content_h = rows_h + pad;
  // Sub-pixel rounding of a list that fits is not worth scrolling.
  const float overflow = content_h - list_clip.h;
  const float max_scroll = overflow >= 1.0F ? overflow : 0.0F;
  const float raw_scroll =
      std::isfinite(state.sound_source_scroll_offset) ? state.sound_source_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);
  const Rect panel_rect =
      add_sheet_chrome(f, "sheet_panel", sheet, pad, pad_top, header_h, row_gap, title_style);

  const float item_x = column.x + pad;
  const float text_x = item_x + row_pad_x;
  const float radius_card = f.px(f.theme.radius_card);
  float y = list_y - scroll;
  rows.push_back({"close"});
  for (std::size_t i = 0; i < options.size(); ++i) {
    const SoundOption& opt = options[i];
    const Measured& m = measured[i];
    WidgetBox row =
        button_box(opt.id, opt.title, {item_x, y, inner_w, m.height}, f.theme.ink, radius_card);
    row.bg_rgba = f.theme.raised;
    if (opt.selected) {
      mark_on(f, row);
    }
    row.clip_rect = list_clip;
    row.action = opt.action;
    row.action_args = opt.action_args;
    f.add(std::move(row));
    const float text_y = y + (m.height - m.title_h - m.sub_h) * 0.5F;
    WidgetBox title = text_box(opt.id + "_title", opt.title, {text_x, text_y, text_w, m.title_h},
                               f.theme.ink, row_title_style, m.title_d);
    title.clip_rect = list_clip;
    title.focus_owner = opt.id;
    f.add(std::move(title));
    WidgetBox sub =
        text_box(opt.id + "_subtitle", opt.subtitle, {text_x, text_y + m.title_h, text_w, m.sub_h},
                 f.theme.ink_secondary, row_sub_style, m.sub_d);
    sub.clip_rect = list_clip;
    sub.focus_owner = opt.id;
    f.add(std::move(sub));
    rows.push_back({opt.id});
    y += m.height + row_gap;
  }

  add_scroll_indicator(f, column, list_clip, scroll, max_scroll);

  f.result.settings_scroll = SettingsScrollInfo{
      .open = true,
      .title = sheet_title(state),
      .panel_rect = panel_rect,
      .content_rect = list_clip,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = options.empty() ? 0.0F : rows_h / static_cast<float>(options.size()),
  };
  f.result.initial_focus_id = "sound_device_0";
  return sheet;
}

// One of the texts listed in About. Only the lines in view are laid out, however long it is.
Rect layout_license(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const Rect sheet = sheet_area(f);
  const bool compact = is_short(f);
  const float pad = f.px(16.0F);
  const float pad_top = header_pad(f, pad);
  const TextStyle title_style = header_style(f);
  const TextStyle style = f.form == FormFactor::Tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float text_y = sheet.y + pad_top + header_h + f.px(compact ? 4.0F : 8.0F);
  const Rect content{sheet.x, text_y, sheet.w, std::max(0.0F, sheet.y + sheet.h - text_y)};
  const Rect column = sheet_column(f, sheet);
  const float text_x = column.x + pad;
  const float inner_w = std::max(0.0F, column.w - 2.0F * pad);
  const float line_h = f.line(style);

  Rect panel_rect = sheet;
  if (sheet.h > 0.0F) {
    panel_rect = add_sheet_chrome(f, "license_panel", sheet, pad, pad_top, header_h, f.px(10.0F),
                                  title_style);
  }
  rows.push_back({"close"});
  f.result.initial_focus_id = "close";

  const LongText* const text =
      state.app_info != nullptr && state.license < state.app_info->licenses.size()
          ? state.app_info->licenses[state.license].text.get()
          : nullptr;
  if (text == nullptr) {
    return sheet;
  }
  const std::vector<LongText::Line>& lines = text->wrap(style, inner_w, f.text);
  const float content_h = static_cast<float>(lines.size()) * line_h + pad;
  const float max_scroll = std::max(0.0F, content_h - content.h);
  const float wanted = state.license_scroll_offset;
  const float scroll = std::clamp(std::isfinite(wanted) ? wanted : 0.0F, 0.0F, max_scroll);

  const auto first = static_cast<std::size_t>(scroll / line_h);
  const std::size_t end =
      std::min(lines.size(), static_cast<std::size_t>(std::ceil((scroll + content.h) / line_h)));
  const auto top_of = [&](std::size_t line) {
    return text_y - scroll + static_cast<float>(line) * line_h;
  };
  for (std::size_t i = first; i < end;) {
    const std::size_t paragraph = lines[i].paragraph;
    std::size_t last = i;
    while (last < end && lines[last].paragraph == paragraph) {
      ++last;
    }
    if (!lines[i].text.empty()) {
      // A screen reader gets the whole paragraph, also when it is partly out of view.
      const std::string id = "license_paragraph_" + std::to_string(paragraph);
      WidgetBox whole =
          fill_box(id, {text_x, top_of(i), inner_w, static_cast<float>(last - i) * line_h},
                   {0, 0, 0, 0}, 0.0F);
      whole.accessible_label = text->paragraphs()[paragraph];
      whole.passive = true;
      whole.clip_rect = content;
      f.add(std::move(whole));
      for (std::size_t n = i; n < last; ++n) {
        WidgetBox line = text_box("license_line_" + std::to_string(n), lines[n].text,
                                  {text_x, top_of(n), inner_w, line_h}, f.theme.ink, style, f.text);
        line.clip_rect = content;
        line.focus_owner = id;
        f.add(std::move(line));
      }
    }
    i = last;
  }

  add_scroll_indicator(f, column, content, scroll, max_scroll);

  f.result.settings_scroll = SettingsScrollInfo{
      .open = true,
      .title = sheet_title(state),
      .panel_rect = panel_rect,
      .content_rect = content,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = 3.0F * line_h,
      .line_height = line_h,
  };
  return sheet;
}

} // namespace

// Every sheet. The TV library is layout_tv_library().
Rect layout_sheet(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  if (state.screen == UiScreen::Library) {
    return layout_library(f);
  }
  if (state.screen == UiScreen::Mood) {
    return layout_mood_sheet(f, rows);
  }
  if (state.screen == UiScreen::License) {
    return layout_license(f, rows);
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
  return layout_settings(f, rows); // Settings and About.
}

} // namespace spectrae::ui::detail
