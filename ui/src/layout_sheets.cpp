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

Rect layout_library(Frame& f) {
  if (f.form == FormFactor::Tv) {
    return layout_tv_library(f);
  }
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect sheet = sheet_area(f);

  const TextStyle title_style = header_style(f);
  const TextStyle name_style = tv ? TextStyle::TvCardName : TextStyle::Label;
  const TextStyle author_style = TextStyle::Caption;
  const TextStyle chip_style = TextStyle::Label;
  const bool compact = is_short(f);
  const float pad = f.px(16.0F);
  const float pad_top = header_pad(f, pad);
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float header_gap = f.px(10.0F);
  const float section_gap = f.px(compact ? 8.0F : 12.0F);
  const float grid_top_gap = f.px(compact ? 8.0F : 16.0F);
  const float inner_w = std::max(0.0F, sheet.w - 2.0F * pad);
  const float content_x = sheet.x + pad;

  const bool cache_valid = state.library_cache != nullptr &&
                           state.library_cache->counts.total() == state.visuals.size() &&
                           state.library_cache->filter == state.library_filter &&
                           state.library_cache->filtered_indices.size() ==
                               state.library_cache->counts.count_for(state.library_filter);
  const LibraryCounts counts =
      cache_valid ? state.library_cache->counts : count_library_visuals(state.visuals);
  const std::size_t filtered_count = counts.count_for(state.library_filter);

  // Chip strip metrics.
  const float chip_h = std::max(f.px(48.0F), f.line(chip_style) + f.px(12.0F));
  const float chip_pad_x = f.px(14.0F);
  const float chip_gap = f.px(8.0F);
  std::array<std::string, kLibraryFilters.size()> chip_labels;
  std::array<float, kLibraryFilters.size()> chip_widths{};
  float chips_content_w = 0.0F;
  for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
    const LibraryFilter filter = kLibraryFilters[i];
    chip_labels[i] = std::string(library_filter_label(filter, state.language)) + " " +
                     std::to_string(counts.count_for(filter));
    const float text_w = std::ceil(measure_text(chip_style, chip_labels[i], f.text));
    chip_widths[i] = std::max(f.px(48.0F), text_w + 2.0F * chip_pad_x);
    chips_content_w += chip_widths[i] + (i > 0U ? chip_gap : 0.0F);
  }
  // A short sheet shows the chips between the title and Close, when enough of them fits there.
  const float title_w = std::ceil(measure_text(title_style, sheet_title(state), f.text));
  const float inline_x = content_x + title_w + header_gap;
  const float inline_w = content_x + inner_w - f.px(48.0F) - header_gap - inline_x;
  // A mouse cannot drag the strip: there the chips wrap below the title instead.
  const bool wrap_chips = f.pointer();
  const bool inline_chips = compact && !wrap_chips && inline_w >= f.px(kMinInlineChipsWidthDp);
  const float row_h = std::max(header_h, inline_chips ? chip_h : 0.0F);
  const float header_bottom = sheet.y + pad_top + row_h;
  const float chips_x = inline_chips ? inline_x : content_x;
  const float chips_w = inline_chips ? inline_w : inner_w;
  const float chips_y =
      inline_chips ? sheet.y + pad_top + (row_h - chip_h) * 0.5F : header_bottom + section_gap;
  // Where each chip is in the strip before it scrolls.
  std::array<Rect, kLibraryFilters.size()> chip_rects{};
  std::array<std::size_t, kLibraryFilters.size()> chip_rows{};
  std::size_t last_chip_row = 0;
  float chip_x = chips_x;
  float chip_y = chips_y;
  for (std::size_t i = 0; i < chip_rects.size(); ++i) {
    if (wrap_chips && i > 0U && chip_x + chip_widths[i] > chips_x + chips_w) {
      chip_x = chips_x;
      chip_y += chip_h + chip_gap;
      ++last_chip_row;
    }
    chip_rects[i] = {chip_x, chip_y, chip_widths[i], chip_h};
    chip_rows[i] = last_chip_row;
    chip_x += chip_widths[i] + chip_gap;
  }
  const float chips_bottom = chip_y + chip_h;
  const bool show_chips = sheet.y + sheet.h >= chips_bottom;
  const Rect chips_rect{chips_x, chips_y, chips_w, show_chips ? chips_bottom - chips_y : 0.0F};
  const float chips_max_scroll =
      show_chips && !wrap_chips ? std::max(0.0F, chips_content_w - chips_w) : 0.0F;
  const float raw_chip_scroll =
      std::isfinite(state.library_chip_scroll_offset) ? state.library_chip_scroll_offset : 0.0F;
  const float chip_scroll = std::clamp(raw_chip_scroll, 0.0F, chips_max_scroll);
  for (Rect& rect : chip_rects) {
    rect.x -= chip_scroll;
  }

  // 16:9 card metrics.
  const float col_gap = f.px(12.0F);
  const auto fitting =
      static_cast<std::size_t>((inner_w + col_gap) / (f.px(kMinCardWidthDp) + col_gap));
  const std::size_t columns = is_drawer(f) ? std::max(kMinGridColumns, fitting) : kMinGridColumns;
  const float row_gap = f.px(compact ? 10.0F : 16.0F);
  const float card_w = std::max(0.0F, inner_w - static_cast<float>(columns - 1U) * col_gap) /
                       static_cast<float>(columns);
  const float thumb_h = card_w * 9.0F / 16.0F;
  const float text_gap = f.px(6.0F);
  const float name_h = f.line(name_style);
  const float author_h = f.line(author_style);
  const float card_h = thumb_h + text_gap + name_h + author_h;
  const float row_stride = card_h + row_gap;

  const float below_chips =
      show_chips && !inline_chips ? chips_bottom + grid_top_gap : header_bottom + section_gap;
  // Restore all stays above the hidden visuals while they scroll.
  const Rect restore_rect{content_x, below_chips, inner_w, chip_h};
  const bool restore_all = state.library_filter == LibraryFilter::Hidden && filtered_count > 0U &&
                           sheet.y + sheet.h >= below_chips + chip_h;
  const float grid_y = restore_all ? below_chips + chip_h + section_gap : below_chips;
  const float grid_h = std::max(0.0F, sheet.y + sheet.h - grid_y);
  const Rect grid_rect{content_x, grid_y, inner_w, grid_h};

  const std::size_t row_count = (filtered_count + columns - 1U) / columns;
  const float content_h =
      row_count > 0U ? static_cast<float>(row_count) * row_stride - row_gap + pad : 0.0F;
  const float max_scroll = std::max(0.0F, content_h - grid_h);
  const float raw_scroll =
      std::isfinite(state.library_scroll_offset) ? state.library_scroll_offset : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  // Panel background and header (drawn before scrolled items for contrast checks and z-order).
  Rect panel_rect = sheet;
  if (sheet.h > 0.0F) {
    panel_rect = add_sheet_panel(f, "library_panel", sheet);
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
    for (std::size_t i = 0; i < kLibraryFilters.size(); ++i) {
      const LibraryFilter filter = kLibraryFilters[i];
      const bool selected = filter == state.library_filter;
      std::string id = library_chip_id(filter);
      WidgetBox chip =
          button_box(id,
                     words::kChipCount.in(state.language, counts.count_for(filter),
                                          library_filter_label(filter, state.language)),
                     chip_rects[i], f.theme.ink, chip_h * 0.5F);
      chip.bg_rgba = f.theme.raised;
      if (selected) {
        mark_on(f, chip);
      }
      chip.text_style = chip_style;
      chip.text_density = f.text;
      chip.center_text = true;
      chip.text_width_px = measure_text(chip_style, chip_labels[i], f.text);
      chip.available_text_width_px =
          std::max(chip.text_width_px, chip_widths[i] - 2.0F * chip_pad_x);
      chip.label = chip_labels[i];
      chip.clip_rect = chips_rect;
      chip.action = UiAction::SetLibraryFilter;
      chip.action_args.filter = filter;
      f.add(std::move(chip));
      chip_ids.push_back(std::move(id));
    }
  }
  if (inline_close) {
    f.add(std::move(*inline_close));
  }

  const std::string restore_id = restore_all ? "library_restore_all" : "";
  if (restore_all) {
    f.add(sheet_button(f, restore_id, f.tr(words::kRestoreAll), restore_rect, TextStyle::Label,
                       f.theme.raised, chip_pad_x, chip_h * 0.5F, false, UiAction::UnhideAll));
  }

  // Virtualized grid: lay out only visible rows plus one row above and below.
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
    const std::size_t first_idx = first_row * columns;
    const std::size_t end_idx = std::min(filtered_count, end_row * columns);
    const std::size_t visible_idx = first_visible_row * columns;
    if (visible_idx < filtered_count) {
      first_visible_card = library_card_id(visible_idx);
    }

    const float radius_card = f.px(f.theme.radius_card);
    const float badge_inset = f.px(6.0F);
    const float heart_side = f.px(28.0F);
    const float heart_icon = f.px(16.0F);
    const float flash_h = std::max(f.px(22.0F), f.line(TextStyle::Caption) + f.px(4.0F));
    const float flash_pad_x = f.px(8.0F);

    const auto emit_card = [&](std::size_t filtered_idx, const VisualItem& item) {
      const std::size_t row = filtered_idx / columns;
      const std::size_t col = filtered_idx % columns;
      const float card_x = content_x + static_cast<float>(col) * (card_w + col_gap);
      const float card_y = grid_y + static_cast<float>(row) * row_stride - scroll;
      const bool current = !state.visual_id.empty() && item.id == state.visual_id;
      const bool show_flashes = state.skip_flashing && item.flashing;
      std::string id = library_card_id(filtered_idx);

      // Interactive card target (covers thumbnail + title + author).
      WidgetBox card = button_box(id, card_accessible_label(f, item, current, show_flashes),
                                  {card_x, card_y, card_w, card_h}, f.theme.ink, radius_card);
      card.focus_fill = false;
      card.active = current;
      card.clip_rect = grid_rect;
      card.action = item.hidden ? UiAction::RestoreVisual : UiAction::SelectPreset;
      card.action_args.visual_id = item.id;
      f.add(std::move(card));

      const Rect thumb_rect{card_x, card_y, card_w, thumb_h};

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

      // What a press on a hidden visual does (bottom left, on `pane`).
      if (item.hidden) {
        const std::string_view restore = f.tr(words::kRestore);
        const float text_w = std::ceil(measure_text(TextStyle::Caption, restore, f.text));
        const float pill_w = text_w + 2.0F * flash_pad_x;
        WidgetBox badge =
            text_box("library_restore_" + std::to_string(filtered_idx), restore,
                     {thumb_rect.x + badge_inset,
                      thumb_rect.y + thumb_rect.h - badge_inset - flash_h, pill_w, flash_h},
                     f.theme.ink, TextStyle::Caption, f.text, true);
        badge.bg_rgba = f.theme.pane;
        badge.corner_radius = std::min(flash_h * 0.5F, f.px(10.0F));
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
    if (cache_valid) {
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
    const std::string_view message = f.tr(empty_library_text(state.library_filter, f.pointer()));
    const float max_text_w = std::max(0.0F, inner_w - 2.0F * pad);
    const std::vector<std::string> lines = wrap_text(TextStyle::Body, message, max_text_w, f.text);
    const float line_h = f.line(TextStyle::Body);
    const float total_h = static_cast<float>(lines.size()) * line_h;
    // The hidden list shows the icon of the button that fills it.
    const float icon_size = f.px(32.0F);
    const float icon_h = icon_size + f.px(12.0F);
    const bool show_icon =
        state.library_filter == LibraryFilter::Hidden && grid_h >= total_h + icon_h;
    float ly = grid_y + std::max(0.0F, (grid_h - total_h - (show_icon ? icon_h : 0.0F)) * 0.5F);
    if (show_icon) {
      f.add(icon_box("library_empty_icon", IconId::Hide,
                     {content_x + pad, ly, max_text_w, icon_size}, f.theme.ink_secondary,
                     icon_size));
      ly += icon_h;
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
      WidgetBox line = text_box(i == 0U ? "library_empty" : "library_empty_" + std::to_string(i),
                                lines[i], {content_x + pad, ly, max_text_w, line_h},
                                f.theme.ink_secondary, TextStyle::Body, f.text, true);
      line.clip_rect = grid_rect;
      f.add(std::move(line));
      ly += line_h;
    }
  }

  add_scroll_indicator(f, sheet, grid_rect, scroll, max_scroll);

  f.result.library_scroll = LibraryScrollInfo{
      .open = true,
      .panel_rect = panel_rect,
      .grid_rect = grid_rect,
      .chips_rect = chips_rect,
      .content_height = content_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .row_height = card_h,
      .row_stride = row_stride,
      .columns = columns,
      .chips_content_width = chips_content_w,
      .chips_scroll_offset = chip_scroll,
      .chips_max_scroll = chips_max_scroll,
      .filtered_count = filtered_count,
      .laid_out_cards = laid_out_cards.size(),
  };

  // Focus links: close -> chips -> Restore all, if there -> first visible row of cards.
  std::vector<FocusLink>& links = f.result.focus_links;
  const std::string first_chip = chip_ids.empty() ? "" : library_chip_id(state.library_filter);
  const std::string first_card = laid_out_cards.empty() ? "" : laid_out_cards.front().second;
  const std::string top_card = !first_visible_card.empty() ? first_visible_card : first_card;
  const std::string chip_down_fallback = restore_all ? restore_id : top_card;
  if (restore_all) {
    links.push_back(FocusLink{
        .from = restore_id, .up = first_chip.empty() ? "close" : first_chip, .down = top_card});
  }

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
    return chip_rects[i].x + chip_rects[i].w * 0.5F;
  };
  // The chip of `row` closest to `x`, or Close when no chips are shown.
  const auto nearest_chip = [&](float x, std::size_t row) -> std::string {
    std::string best = "close";
    float best_dist = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < chip_ids.size(); ++i) {
      const float dist = std::abs(chip_center_x(i) - x);
      if (chip_rows[i] == row && dist < best_dist) {
        best_dist = dist;
        best = chip_ids[i];
      }
    }
    return best;
  };

  for (std::size_t i = 0; i < chip_ids.size(); ++i) {
    const float cx = chip_center_x(i);
    const std::size_t chip_row = chip_rows[i];
    std::string down = chip_down_fallback;
    if (chip_row < last_chip_row) {
      down = nearest_chip(cx, chip_row + 1U);
    } else if (!restore_all) { // Every chip above Restore all leads to it.
      float nearest = 0.0F;
      for (std::size_t col = 0; col < columns && visible_row_offset + col < laid_out_cards.size();
           ++col) {
        const float away = std::abs(card_center_x(col) - cx);
        if (col == 0U || away < nearest) {
          nearest = away;
          down = laid_out_cards[visible_row_offset + col].second;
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

  for (std::size_t i = 0; i < laid_out_cards.size(); ++i) {
    const std::size_t idx = laid_out_cards[i].first;
    const std::size_t col = idx % columns;
    FocusLink link{.from = laid_out_cards[i].second};
    if (i < columns) {
      link.up = restore_all ? restore_id : nearest_chip(card_center_x(col), last_chip_row);
    } else {
      link.up = laid_out_cards[i - columns].second;
    }
    if (i + columns < laid_out_cards.size()) {
      link.down = laid_out_cards[i + columns].second;
    } else if (idx / columns < laid_out_cards.back().first / columns) {
      link.down = laid_out_cards.back().second; // The last row is shorter.
    }
    if (col + 1U < columns && i + 1U < laid_out_cards.size()) {
      link.right = laid_out_cards[i + 1U].second;
    }
    if (col > 0U) {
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

// Settings, and About, which has the same kind of rows.
Rect layout_settings(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const Rect sheet = sheet_area(f);
  const Rect column = sheet_column(f, sheet);
  const TextStyle title_style = header_style(f);
  const TextStyle section_style = tv ? TextStyle::TvRowTitle : TextStyle::Section;
  const TextStyle row_title_style = tv ? TextStyle::TvButton : TextStyle::Body;
  const TextStyle row_sub_style = tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const TextStyle btn_style = tv ? TextStyle::TvButton : TextStyle::Label;

  const bool compact = is_short(f);
  const float pad = f.px(f.width_dp < 380.0F ? 14.0F : 16.0F);
  const float pad_top = header_pad(f, pad);
  const float header_h = std::max(f.px(48.0F), f.line(title_style));
  const float header_gap = f.px(compact ? 4.0F : 8.0F);
  // Leave room for both the scroll indicator and a switch row's expanded focus outline.
  const float right_pad = tv ? pad : f.px(20.0F);
  const float inner_w = std::max(0.0F, column.w - pad - right_pad);
  const float content_x = column.x + pad;
  const float content_y = sheet.y + pad_top + header_h + header_gap;
  const float content_h = std::max(0.0F, sheet.y + sheet.h - content_y);
  const Rect content_rect{sheet.x, content_y, sheet.w, content_h};

  const float min_d = std::min(f.dp, f.text) * 0.72F;
  const float row_title_lh = f.line(row_title_style);
  const float row_sub_lh = f.line(row_sub_style);
  const float section_lh = f.line(section_style);
  const float section_top_gap = f.px(20.0F);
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

  const std::string listening_sub = listening_to_subtitle(f);
  const std::string_view listening_btn =
      f.tr(state.audio_permission_missing ? words::kAllow : words::kChange);
  const std::string mood_sub = f.tr(words::kPoolEvery, {pool_label(state.pool, state.language),
                                                        pace_label(state.interval_seconds)});
  const std::string hidden_sub = state.hidden_count == 0U
                                     ? std::string(f.tr(words::kNoneHidden))
                                     : words::kHiddenCount.in(state.language, state.hidden_count);
  const std::string perf_sub = format_performance_line(state);
  const int bass_pct = std::clamp(state.bass_reaction_percent, core::kMinBassReactionPercent,
                                  core::kMaxBassReactionPercent);
  const std::string bass_value = std::to_string(bass_pct) + "%";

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
  items.reserve(24);
  std::deque<std::string> license_ids; // Item::id points into it.
  const auto push_divider = [&]() {
    items.push_back(Item{.kind = ItemKind::Divider, .height = divider_h});
  };
  const auto push_section = [&](std::string_view id, std::string_view title) {
    if (compact) { // Rows matter more than headers here: only a divider between sections.
      push_divider();
      return;
    }
    Item item{.kind = ItemKind::Section, .id = id, .title = title};
    item.label_density = fit_density(section_style, title, inner_w, f.text, min_d);
    item.height =
        section_top_gap + line_height(section_style, item.label_density) + section_bottom_gap;
    items.push_back(std::move(item));
  };
  const auto button_row_text_w = [&](float button_w) {
    return std::max(0.0F, inner_w - (button_w > 0.0F ? button_w + control_gap : 0.0F));
  };
  // Without a `btn` the row only tells: an action that has nothing to act on has no button, and
  // the subtitle says why.
  const auto push_button_row = [&](std::string_view id, std::string_view title, std::string sub,
                                   std::string_view btn, std::optional<UiAction> action,
                                   UiActionArgs action_args = {}, bool accent = false,
                                   bool whole_subtitle = false) {
    Item item{.kind = ItemKind::ButtonRow,
              .id = id,
              .title = title,
              .subtitle = std::move(sub),
              .button_label = btn,
              .action = action,
              .action_args = std::move(action_args),
              .accent_button = accent};
    if (!btn.empty()) {
      const float max_btn_w = std::min(inner_w * 0.48F, f.px(160.0F));
      item.btn_density =
          fit_density(btn_style, btn, std::max(0.0F, max_btn_w - 2.0F * btn_pad_x), f.text, min_d);
      const float natural_btn_w =
          std::ceil(measure_text(btn_style, btn, item.btn_density)) + 2.0F * btn_pad_x;
      item.button_w = std::clamp(natural_btn_w, f.px(48.0F), std::max(f.px(48.0F), max_btn_w));
    }
    const float text_w = button_row_text_w(item.button_w);
    item.label_density = fit_density(row_title_style, title, text_w, f.text, min_d);
    item.sub_density = f.text;
    if (whole_subtitle) { // One line, shrunk rather than cut.
      item.sub_density = fit_density(row_sub_style, item.subtitle, text_w, f.text, min_d);
      item.sub_lines = {item.subtitle};
    } else {
      item.sub_lines = wrap_subtitle(item.subtitle, text_w);
    }
    const float text_h = line_height(row_title_style, item.label_density) +
                         static_cast<float>(item.sub_lines.size()) * row_sub_lh;
    item.height = std::max({f.px(56.0F), btn_h + 2.0F * row_pad_y, text_h + 2.0F * row_pad_y});
    items.push_back(std::move(item));
  };
  const auto push_switch_row = [&](std::string_view id, std::string_view title, std::string sub,
                                   bool on, UiAction action, bool fit_subtitle = false) {
    Item item{.kind = ItemKind::SwitchRow,
              .id = id,
              .title = title,
              .subtitle = std::move(sub),
              .action = action,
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
              .title = f.tr(words::kBass),
              .subtitle = bass_value};
    const float val_w = std::ceil(measure_text(row_sub_style, bass_value, f.text));
    const float title_w = std::max(0.0F, inner_w - val_w - control_gap);
    item.label_density = fit_density(row_title_style, item.title, title_w, f.text, min_d);
    const float top_h = std::max(line_height(row_title_style, item.label_density), row_sub_lh);
    item.height = row_pad_y + top_h + slider_hit_h;
    items.push_back(std::move(item));
  };

  const auto push_frame_limit = [&]() {
    Item item{.kind = ItemKind::FrameLimit,
              .id = "settings_frame_limit",
              .title = f.tr(words::kFrameLimit)};
    item.label_density = fit_density(row_title_style, item.title, inner_w, f.text, min_d);
    item.sub_density = f.text;
    item.sub_lines = wrap_subtitle(f.tr(words::kFrameLimitAbout), inner_w);
    item.height = row_pad_y + line_height(row_title_style, item.label_density) +
                  static_cast<float>(item.sub_lines.size()) * row_sub_lh + f.px(8.0F) + btn_h +
                  row_pad_y;
    items.push_back(std::move(item));
  };

  const std::string version = state.app_info != nullptr && !state.app_info->version.empty()
                                  ? f.tr(words::kVersion, {state.app_info->version})
                                  : std::string(f.tr(words::kVersionUnknown));
  const float logo_size = f.px(56.0F);
  const TextStyle app_name_style = tv ? TextStyle::TvRowTitle : TextStyle::Name;
  const float logo_inset = logo_size * 0.22F; // The logo has a clear margin around it.
  const float app_text_x = logo_size - 2.0F * logo_inset + control_gap;
  const TextStyle paragraph_style = tv ? TextStyle::TvAuthor : TextStyle::Paragraph;
  const TextStyle warning_style = tv ? TextStyle::TvButton : TextStyle::Body;
  // `title` holds the whole text for screen readers.
  const auto push_paragraph = [&](std::string_view id, std::string_view text, TextStyle style) {
    Item item{.kind = ItemKind::Paragraph, .id = id, .title = text};
    item.sub_lines = wrap_lines(style, text, inner_w, f.text);
    item.height = static_cast<float>(item.sub_lines.size()) * f.line(style) + 2.0F * row_pad_y;
    items.push_back(std::move(item));
  };

  if (state.screen == UiScreen::About) {
    Item app{.kind = ItemKind::AppName, .subtitle = version};
    app.sub_lines = wrap_lines(row_sub_style, app.subtitle, inner_w - app_text_x, f.text);
    app.height = std::max(logo_size, f.line(app_name_style) +
                                         static_cast<float>(app.sub_lines.size()) * row_sub_lh) +
                 2.0F * row_pad_y;
    items.push_back(std::move(app));
    push_paragraph("about_copyright", f.tr(words::kCopyright), paragraph_style);
    push_divider();
    push_button_row("about_source", f.tr(words::kSourceCode), std::string(kSourceUrl.substr(8)),
                    f.tr(words::kOpen), UiAction::OpenSourceCode, {}, false, true);
    push_divider();
    push_button_row("about_privacy", f.tr(words::kPrivacyPolicy),
                    std::string(kPrivacyPolicyUrl.substr(8)), f.tr(words::kOpen),
                    UiAction::OpenPrivacyPolicy, {}, false, true);

    push_section("about_section_flashing", f.tr(words::kFlashingImages));
    push_paragraph("about_warning", f.tr(words::kFlashingWarning), warning_style);

    if (state.app_info != nullptr && !state.app_info->licenses.empty()) {
      push_section("about_section_licenses", f.tr(words::kLicenses));
      for (std::size_t i = 0; i < state.app_info->licenses.size(); ++i) {
        const AppInfo::License& license = state.app_info->licenses[i];
        if (i > 0U) {
          push_divider();
        }
        const bool found = license.text != nullptr;
        push_button_row(license_ids.emplace_back(license_row_id(i)), f.tr(license.title),
                        std::string(f.tr(found ? license.about : words::kLicenseMissing)),
                        found ? f.tr(words::kRead) : "", UiAction::OpenScreen,
                        {.screen = UiScreen::License, .license = i});
      }
    }
  } else {
    push_section("settings_section_sound", f.tr(words::kSound));
    push_button_row("settings_listening", f.tr(words::kListeningTo), listening_sub, listening_btn,
                    state.audio_permission_missing ? UiAction::AllowAudioAccess
                                                   : UiAction::OpenScreen,
                    {.screen = UiScreen::SoundSource}, state.audio_permission_missing);
    push_divider();
    push_bass_slider();

    push_section("settings_section_playback", f.tr(words::kPlayback));
    push_button_row("settings_mood", f.tr(words::kWhatPlaysNext), mood_sub, f.tr(words::kChange),
                    UiAction::OpenScreen, {.screen = UiScreen::Mood});
    push_divider();
    push_switch_row("settings_skip_flashing", f.tr(words::kSkipFlashing),
                    std::string(f.tr(words::kSkipFlashingAbout)), state.skip_flashing,
                    UiAction::ToggleSkipFlashing);
    push_divider();
    push_switch_row("settings_keep_clean", f.tr(words::kKeepClean),
                    std::string(f.tr(words::kKeepCleanAbout)), state.keep_screen_clean,
                    UiAction::ToggleKeepScreenClean);

    push_section("settings_section_visuals", f.tr(words::kYourVisuals));
    push_button_row("settings_add_visuals", f.tr(words::kAddVisuals),
                    std::string(f.tr(state.import_supported ? words::kAddVisualsAbout
                                                            : words::kAddVisualsNoOpenGl)),
                    state.import_supported ? f.tr(words::kAdd) : "", UiAction::ImportVisuals);
    push_divider();
    const bool can_export = state.exportable_count > 0U;
    push_button_row("settings_export_liked", f.tr(words::kExportLiked),
                    std::string(f.tr(can_export                ? words::kExportLikedAbout
                                     : state.liked_count == 0U ? words::kNothingLiked
                                                               : words::kBuiltInNoFile)),
                    can_export ? f.tr(words::kExport) : "", UiAction::ExportLiked);
    if (tv) { // Elsewhere the library lists them.
      push_divider();
      push_button_row("settings_restore_hidden", f.tr(words::kHiddenVisuals), hidden_sub,
                      state.hidden_count > 0U ? f.tr(words::kRestoreAll) : "", UiAction::UnhideAll);
    }

    push_section("settings_section_advanced", f.tr(words::kAdvanced));
    push_switch_row("settings_performance", f.tr(words::kPerformance), perf_sub,
                    state.show_performance, UiAction::ToggleShowPerformance, true);
    push_divider();
    if (state.vsync) {
      if (state.vsync_refused) {
        push_button_row(
            "settings_vsync", f.tr(words::kVsync),
            std::string(f.tr(*state.vsync ? words::kVsyncStuckOn : words::kVsyncStuckOff)), "",
            std::nullopt);
      } else {
        push_switch_row("settings_vsync", f.tr(words::kVsync),
                        std::string(f.tr(words::kVsyncAbout)), *state.vsync, UiAction::ToggleVsync);
      }
      push_divider();
    }
    push_frame_limit();
    push_divider();
    push_button_row("settings_about", f.tr(words::kAbout), version, f.tr(words::kOpen),
                    UiAction::OpenScreen, {.screen = UiScreen::About});
  }

  float total_h = pad;
  for (const Item& item : items) {
    total_h += item.height;
  }
  const float max_scroll = std::max(0.0F, total_h - content_h);
  const float wanted =
      state.screen == UiScreen::About ? state.about_scroll_offset : state.settings_scroll_offset;
  const float raw_scroll = std::isfinite(wanted) ? wanted : 0.0F;
  const float scroll = std::clamp(raw_scroll, 0.0F, max_scroll);

  Rect panel_rect = sheet;
  if (sheet.h > 0.0F) {
    panel_rect = add_sheet_chrome(f, "settings_panel", sheet, pad, pad_top, header_h, f.px(10.0F),
                                  title_style);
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
      const float text_h = line_height(section_style, item.label_density);
      WidgetBox hdr = text_box(std::string(item.id), item.title,
                               {content_x, y + section_top_gap, inner_w, text_h}, f.theme.ink,
                               section_style, item.label_density);
      hdr.clip_rect = content_rect;
      f.add(std::move(hdr));
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::AppName) {
      const float name_h = f.line(app_name_style);
      const float text_h = name_h + static_cast<float>(item.sub_lines.size()) * row_sub_lh;
      const float text_x = content_x + app_text_x;
      const float text_w = std::max(0.0F, inner_w - app_text_x);
      float text_y = y + (item.height - text_h) * 0.5F;
      WidgetBox logo = icon_box(
          "about_logo", IconId::Logo,
          {content_x - logo_inset, y + (item.height - logo_size) * 0.5F, logo_size, logo_size},
          f.theme.ink, logo_size);
      logo.clip_rect = content_rect;
      f.add(std::move(logo));
      WidgetBox name = text_box("about_name", "Spectrae", {text_x, text_y, text_w, name_h},
                                f.theme.ink, app_name_style, f.text);
      name.clip_rect = content_rect;
      f.add(std::move(name));
      text_y += name_h;
      add_text_lines(f, "about_version", item.subtitle, item.sub_lines, text_x, text_y, text_w,
                     f.theme.ink_secondary, row_sub_style, content_rect);
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::Paragraph) {
      const bool warning = item.id == "about_warning";
      add_text_lines(f, item.id, item.title, item.sub_lines, content_x, y + row_pad_y, inner_w,
                     warning ? f.theme.ink : f.theme.ink_secondary,
                     warning ? warning_style : paragraph_style, content_rect);
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::ButtonRow) {
      const float text_w = button_row_text_w(item.button_w);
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
      if (item.button_label.empty()) {
        y += item.height;
        continue;
      }

      const Rect btn_rect{content_x + inner_w - item.button_w, y + (item.height - btn_h) * 0.5F,
                          item.button_w, btn_h};
      const ColorRgba bg = item.accent_button ? f.theme.accent : f.theme.raised;
      const ColorRgba fg = item.accent_button ? f.theme.ink_on_accent : f.theme.ink;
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
      btn.focus_fill = true;
      btn.clip_rect = content_rect;
      btn.action = item.action;
      btn.action_args = item.action_args;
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
      WidgetBox target =
          button_box(std::string(item.id),
                     f.tr(item.toggled ? words::kSwitchOn : words::kSwitchOff, {item.title}),
                     {content_x, y, inner_w, item.height}, f.theme.ink, f.px(f.theme.radius_card));
      if (!item.subtitle.empty()) {
        target.accessible_label += ", " + std::string(item.subtitle);
      }
      target.active = item.toggled;
      target.focus_pad_dp = kRowFocusPadDp;
      target.clip_rect = content_rect;
      target.action = item.action;
      target.action_args = item.action_args;
      f.add(std::move(target));

      WidgetBox title = text_box(std::string(item.id) + "_title", item.title,
                                 {content_x, text_y, text_w, title_h}, f.theme.ink, row_title_style,
                                 item.label_density);
      title.clip_rect = content_rect;
      title.focus_owner = std::string(item.id);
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
      track.focus_owner = std::string(item.id);
      f.add(std::move(track));
      const float knob_pad = (switch_h - switch_knob) * 0.5F;
      const float knob_x =
          item.toggled ? track_x + switch_w - knob_pad - switch_knob : track_x + knob_pad;
      WidgetBox knob = fill_box(std::string(item.id) + "_knob",
                                {knob_x, track_y + knob_pad, switch_knob, switch_knob}, f.theme.ink,
                                switch_knob * 0.5F);
      knob.passive = true;
      knob.clip_rect = content_rect;
      knob.focus_owner = std::string(item.id);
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
      WidgetBox slider =
          button_box("settings_bass_slider", f.tr(words::kBassPercent, {std::to_string(bass_pct)}),
                     bass_slider_rect, f.theme.ink, f.px(f.theme.radius_card));
      slider.focus_pad_dp = kRowFocusPadDp;
      // The title sits right above: the fill and its outline stay inside the slider to clear it.
      const float inset = f.px(f.theme.focus_ring_gap + f.theme.focus_ring_width);
      slider.focus_rect = Rect{bass_slider_rect.x, bass_slider_rect.y + inset, bass_slider_rect.w,
                               bass_slider_rect.h - 2.0F * inset};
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
      track.focus_owner = "settings_bass_slider";
      f.add(std::move(track));
      const float fill_w = std::clamp(frac, 0.0F, 1.0F) * track_w;
      if (fill_w > 0.0F) {
        WidgetBox fill = fill_box("settings_bass_fill", {track_x, track_y, fill_w, slider_track_h},
                                  f.theme.accent, slider_track_h * 0.5F);
        fill.passive = true;
        fill.clip_rect = content_rect;
        fill.focus_owner = "settings_bass_slider";
        f.add(std::move(fill));
      }
      const float knob_x = track_x + fill_w - slider_knob_d * 0.5F;
      const float knob_y = bass_slider_rect.y + (bass_slider_rect.h - slider_knob_d) * 0.5F;
      WidgetBox knob =
          fill_box("settings_bass_knob", {knob_x, knob_y, slider_knob_d, slider_knob_d},
                   f.theme.ink, slider_knob_d * 0.5F);
      knob.passive = true;
      knob.clip_rect = content_rect;
      knob.focus_owner = "settings_bass_slider";
      knob.focus_bg_rgba = f.theme.ink_on_light;
      f.add(std::move(knob));
      rows.push_back({"settings_bass_slider"});
      y += item.height;
      continue;
    }
    if (item.kind == ItemKind::FrameLimit) {
      const float title_h = line_height(row_title_style, item.label_density);
      const float text_h = title_h + static_cast<float>(item.sub_lines.size()) * row_sub_lh;
      WidgetBox title = text_box(std::string(item.id) + "_title", item.title,
                                 {content_x, y + row_pad_y, inner_w, title_h}, f.theme.ink,
                                 row_title_style, item.label_density);
      title.clip_rect = content_rect;
      f.add(std::move(title));
      add_subtitle_lines(f, item.id, item.sub_lines, content_x, y + row_pad_y + title_h, inner_w,
                         row_sub_lh, row_sub_style, item.sub_density, content_rect);

      const float radius = f.px(f.theme.radius_card);
      const Rect track_rect{content_x, y + row_pad_y + text_h + f.px(8.0F), inner_w, btn_h};
      WidgetBox track =
          fill_box(std::string(item.id) + "_track", track_rect, f.theme.raised, radius);
      track.passive = true;
      track.clip_rect = content_rect;
      f.add(std::move(track));
      // Each button is as wide as its label needs, so the gaps are even and, where the labels do
      // not fit, all of them shrink by the same amount.
      const float choice_pad = f.px(4.0F);
      const float count = static_cast<float>(kFrameLimitChoices.size());
      float labels_w = 0.0F;
      for (const FrameLimitChoice& spec : kFrameLimitChoices) {
        labels_w += measure_text(btn_style, f.tr(spec.label), f.text);
      }
      const float room = std::max(0.0F, inner_w - 2.0F * choice_pad * count);
      const float shrink = std::min(1.0F, room / labels_w);
      const float spare = std::max(0.0F, room - labels_w) / count;
      float choice_x = content_x;
      std::vector<std::string> focus_row;
      for (const FrameLimitChoice& spec : kFrameLimitChoices) {
        const float choice_w =
            measure_text(btn_style, f.tr(spec.label), f.text) * shrink + 2.0F * choice_pad + spare;
        WidgetBox button = sheet_button(
            f, std::string(spec.id), f.tr(spec.label), {choice_x, track_rect.y, choice_w, btn_h},
            btn_style, ColorRgba{0, 0, 0, 0}, choice_pad, radius, state.frame_limit_fps == spec.fps,
            UiAction::SetFrameLimit, {.fps = spec.fps});
        choice_x += choice_w;
        button.accessible_label = f.tr(words::kFrameLimitChoice, {f.tr(spec.label)});
        button.clip_rect = content_rect;
        f.add(std::move(button));
        focus_row.emplace_back(spec.id);
      }
      rows.push_back(std::move(focus_row));
      y += item.height;
    }
  }

  add_scroll_indicator(f, column, content_rect, scroll, max_scroll);

  f.result.settings_scroll = SettingsScrollInfo{
      .open = true,
      .title = sheet_title(state),
      .panel_rect = panel_rect,
      .content_rect = content_rect,
      .bass_slider_rect = bass_slider_rect,
      .content_height = total_h,
      .scroll_offset = scroll,
      .max_scroll = max_scroll,
      .item_stride = row_title_lh + row_sub_lh + 2.0F * row_pad_y,
  };
  f.result.initial_focus_id =
      state.screen == UiScreen::About ? "about_source" : "settings_listening";
  (void)section_lh;
  return sheet;
}

Rect layout_sound_source(Frame& f, FocusRows& rows) {
  const UiState& state = f.state;
  const bool tv = f.form == FormFactor::Tv;
  const bool pointer = f.pointer();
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

  struct Option {
    std::string id;
    std::string title;
    std::string subtitle;
    UiAction action = UiAction::SelectAudioSource;
    UiActionArgs action_args{};
    bool selected = false;
  };
  const bool microphone =
      !state.demo_mode && sound_source(state.audio_source_label) == SoundSource::Microphone;
  const bool device = !state.demo_mode && !microphone;
  std::vector<Option> options;
  if (pointer) {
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
    const Option& opt = options[i];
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
