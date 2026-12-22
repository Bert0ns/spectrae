#include "layout_parts.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

// The controls: a dock on phones and foldables, a bar in landscape and on desktop, and the labeled
// TV panel.
namespace spectrae::ui::detail {
namespace {

// Below this width the dock's row of buttons does not fit at full size.
constexpr float kCompactDockWidthDp = 380.0F;
constexpr float kWideDockWidthDp = 452.0F;
constexpr float kStackedMoodWidthDp = 1000.0F;
constexpr std::string_view kStaying = "Staying";
// Reserves room, so the layout does not move as the seconds run.
constexpr std::string_view kLongestCountdown = "88 min";

struct Styles {
  TextStyle name = TextStyle::Name;
  TextStyle author = TextStyle::Secondary;
  TextStyle mood = TextStyle::Label;
  TextStyle detail = TextStyle::Secondary;
};

Styles styles_for(const Frame&) {
  return {};
}

std::string_view pool_name(core::PlaybackPool pool) {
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

// What the mood button says: the pool, and when it moves on. A screen reader hears `spoken`, which
// says what the number is.
struct MoodText {
  std::string mood;
  std::string detail;
  std::string spoken;
};

MoodText mood_text(const Frame& f) {
  const UiState& state = f.state;
  MoodText text{std::string(pool_name(state.pool)), "", ""};
  if (state.locked) {
    text.detail = kStaying;
    text.spoken = "staying";
  } else if (state.seconds_left) {
    text.detail = countdown_text(*state.seconds_left);
    text.spoken = "next in " + text.detail;
  }
  return text;
}

std::string mood_accessible_label(const MoodText& text) {
  std::string label = "What plays next: " + text.mood;
  if (!text.spoken.empty()) {
    label += ", " + text.spoken;
  }
  return label;
}

void icon_button(Frame& f, std::string id, std::string label, IconId icon, Rect rect, ColorRgba fg,
                 float icon_dp) {
  WidgetBox box = button_box(std::move(id), std::move(label), rect, fg, rect.w * 0.5F);
  box.icon = icon;
  box.icon_px = f.px(icon_dp);
  f.add(std::move(box));
}

void like_button(Frame& f, Rect rect) {
  icon_button(f, "favorite", f.state.liked ? "Remove like" : "Like",
              f.state.liked ? IconId::HeartFilled : IconId::Heart, rect, f.theme.ink, 28.0F);
  if (f.state.liked) {
    mark_on(f, f.result.widgets.back());
  }
}

void previous_button(Frame& f, Rect rect) {
  icon_button(f, "prev", "Previous visual", IconId::ChevronLeft, rect, f.theme.ink, 32.0F);
}

void next_button(Frame& f, Rect rect) {
  icon_button(f, "next", "Next visual", IconId::ChevronRight, rect, f.theme.ink, 32.0F);
}

// The ring fills with the time the visual has played. A held visual has a filled pin.
void stay_button(Frame& f, Rect rect) {
  const bool held = f.state.locked;
  WidgetBox box = button_box("play_pause_lock", held ? "Stop staying" : "Stay on this visual", rect,
                             f.theme.ink, rect.w * 0.5F);
  box.icon = held ? IconId::PinFilled : IconId::Pin;
  box.icon_px = f.px(28.0F);
  box.bg_rgba = f.theme.raised;
  if (held) {
    mark_on(f, box);
  } else {
    box.track_rgba = f.theme.line;
    box.ring_px = f.px(4.0F);
    if (f.state.seconds_left) {
      box.arc_rgba = f.theme.accent;
    }
  }
  f.add(std::move(box));
}

// Name over author, centered in `area`.
void name_block(Frame& f, Rect area) {
  const Styles styles = styles_for(f);
  const float name_h = f.line(styles.name);
  const float author_h = f.state.author.empty() ? 0.0F : f.line(styles.author);
  const float top = area.y + (area.h - name_h - author_h) * 0.5F;
  f.add(text_box("preset_title", f.state.title, {area.x, top, area.w, name_h}, f.theme.ink,
                 styles.name, f.text));
  if (!f.state.author.empty()) {
    f.add(text_box("preset_author", f.state.author, {area.x, top + name_h, area.w, author_h},
                   f.theme.ink_secondary, styles.author, f.text));
  }
}

float name_block_height(const Frame& f) {
  const Styles styles = styles_for(f);
  return f.line(styles.name) + (f.state.author.empty() ? 0.0F : f.line(styles.author));
}

void mood_target(Frame& f, const MoodText& text, Rect rect) {
  f.add(button_box("mood", mood_accessible_label(text), rect, f.theme.ink,
                   std::min(rect.h * 0.5F, f.px(24.0F))));
}

void add_mood_part(Frame& f, WidgetBox part) {
  part.focus_owner = "mood";
  f.add(std::move(part));
}

constexpr float kMoodGapDp = 8.0F;
constexpr float kChevronDp = 20.0F;
constexpr float kDotDp = 4.0F;

// The middle dot between the pool and what happens next, where the two share a line. Drawn, not
// typed, so a screen reader has nothing to read.
WidgetBox separator_dot(const Frame& f, float x, float mid_y) {
  const float side = f.px(kDotDp);
  WidgetBox dot = fill_box("mood_separator", {x, mid_y - side * 0.5F, side, side},
                           f.theme.ink_secondary, side * 0.5F);
  dot.passive = true;
  return dot;
}

// Pool, separator, detail, and chevron in one line, centered in `rect`.
void mood_inline(Frame& f, const MoodText& text, Rect rect) {
  const Styles styles = styles_for(f);
  mood_target(f, text, rect);
  const float gap = f.px(kMoodGapDp);
  const float chevron = f.px(kChevronDp);
  const bool has_detail = !text.detail.empty();
  const float gaps = has_detail ? 2.0F * gap + f.px(kDotDp) : 0.0F;
  const float room = std::max(0.0F, rect.w - f.px(16.0F) - gaps - gap - chevron);
  const float wanted = measure_text(styles.mood, text.mood, f.text) +
                       measure_text(styles.detail, text.detail, f.text);
  // Text larger than the line has room for grows only as far as it fits.
  const float density =
      wanted > room ? std::max(std::min(f.dp, f.text), f.text * 0.999F * room / wanted) : f.text;
  const float mood_w = std::min(room, std::ceil(measure_text(styles.mood, text.mood, density)));
  const float detail_w =
      std::min(room - mood_w, std::ceil(measure_text(styles.detail, text.detail, density)));
  float x = rect.x + (rect.w - mood_w - gaps - detail_w - gap - chevron) * 0.5F;
  add_mood_part(f, text_box("mood_name", text.mood, {x, rect.y, mood_w, rect.h}, f.theme.ink,
                            styles.mood, density));
  x += mood_w;
  if (has_detail) {
    WidgetBox dot = separator_dot(f, x + gap, rect.y + rect.h * 0.5F);
    dot.focus_bg_rgba = f.theme.ink_on_light_secondary;
    add_mood_part(f, std::move(dot));
    x += gaps;
    add_mood_part(f, text_box("mood_detail", text.detail, {x, rect.y, detail_w, rect.h},
                              f.theme.ink_secondary, styles.detail, density));
  }
  x += detail_w + gap;
  add_mood_part(f, icon_box("mood_chevron", IconId::ChevronUp, {x, rect.y, chevron, rect.h},
                            f.theme.ink, chevron));
}

// Pool over detail with the chevron beside them.
void mood_stacked(Frame& f, const MoodText& text, Rect rect) {
  const Styles styles = styles_for(f);
  mood_target(f, text, rect);
  const float chevron = f.px(kChevronDp);
  const float x = rect.x + f.px(12.0F);
  const float w = std::max(0.0F, rect.w - f.px(24.0F) - f.px(kMoodGapDp) - chevron);
  const float mood_h = f.line(styles.mood);
  const float detail_h = text.detail.empty() ? 0.0F : f.line(styles.detail);
  const float top = rect.y + (rect.h - mood_h - detail_h) * 0.5F;
  add_mood_part(
      f, text_box("mood_name", text.mood, {x, top, w, mood_h}, f.theme.ink, styles.mood, f.text));
  if (!text.detail.empty()) {
    add_mood_part(f, text_box("mood_detail", text.detail, {x, top + mood_h, w, detail_h},
                              f.theme.ink_secondary, styles.detail, f.text));
  }
  // The chevron follows the longer text; the button itself keeps its width.
  const float text_w =
      std::min(w, std::ceil(std::max(measure_text(styles.mood, text.mood, f.text),
                                     measure_text(styles.detail, text.detail, f.text))));
  add_mood_part(f, icon_box("mood_chevron", IconId::ChevronUp,
                            {x + text_w + f.px(kMoodGapDp), rect.y, chevron, rect.h}, f.theme.ink,
                            chevron));
}

// Every layout shows, focuses, and reads its buttons in one order: Like, Library, Previous, Stay,
// Next, More, mood, and on desktop Full screen.

// Name and Like, the row of buttons, and the mood button.
float layout_dock(Frame& f, FocusRows& rows) {
  const bool wide = f.form == FormFactor::WideDock;
  const bool compact = !wide && f.width_dp < kCompactDockWidthDp;
  const float panel_w = wide      ? f.px(kWideDockWidthDp)
                        : compact ? f.safe.w - f.px(16.0F)
                                  : f.safe.w - f.px(32.0F);
  const float x = f.safe.x + (f.safe.w - panel_w) * 0.5F;
  const float pad_x = f.px(compact ? 8.0F : 16.0F);
  const float pad_top = f.px(18.0F);
  const float like = f.px(52.0F);
  const float name_row = std::max(like, name_block_height(f));
  const float button_gap = f.px(12.0F);
  const float button_row = f.px(compact ? 64.0F : 76.0F);
  const float mood_h = std::max(f.px(48.0F), f.line(styles_for(f).mood));
  const float height = pad_top + name_row + button_gap + button_row + mood_h + f.px(6.0F);
  const float y = f.safe.y + f.safe.h - f.px(wide ? 28.0F : 20.0F) - height;

  f.add(
      fill_box("transport_dock", {x, y, panel_w, height}, f.theme.pane, f.px(f.theme.radius_dock)));

  const float name_y = y + pad_top;
  const float like_x = x + panel_w - pad_x - like;
  const float name_x = x + pad_x + f.px(8.0F);
  name_block(f, {name_x, name_y, like_x - f.px(12.0F) - name_x, name_row});
  like_button(f, {like_x, name_y + (name_row - like) * 0.5F, like, like});

  // Library, Previous, Stay, Next, More, spread evenly.
  const float sizes[5] = {compact ? 48.0F : 52.0F, compact ? 48.0F : 56.0F, compact ? 64.0F : 76.0F,
                          compact ? 48.0F : 56.0F, compact ? 48.0F : 52.0F};
  const float inner = panel_w - 2.0F * pad_x;
  float used = 0.0F;
  for (const float size : sizes) {
    used += f.px(size);
  }
  const float gap = (inner - used) / 4.0F;
  const float row_y = name_y + name_row + button_gap;
  float bx = x + pad_x;
  const auto slot = [&](int i) {
    const float side = f.px(sizes[i]);
    const Rect rect{bx, row_y + (button_row - side) * 0.5F, side, side};
    bx += side + gap;
    return rect;
  };
  icon_button(f, "presets_drawer", "Library", IconId::Grid, slot(0), f.theme.ink, 26.0F);
  previous_button(f, slot(1));
  stay_button(f, slot(2));
  next_button(f, slot(3));
  icon_button(f, "more", "More", IconId::More, slot(4), f.theme.ink, 26.0F);

  mood_inline(f, mood_text(f), {x + pad_x, row_y + button_row, inner, mood_h});

  rows = {{"favorite"}, {"presets_drawer", "prev", "play_pause_lock", "next", "more"}, {"mood"}};
  return y;
}

// One row: name and Like, the dock's row of five, then mood and on desktop Full screen.
float layout_bar(Frame& f, FocusRows& rows) {
  const float margin = f.px(f.pointer() ? 28.0F : 14.0F);
  const float x = f.safe.x + margin;
  const float panel_w = f.safe.w - 2.0F * margin;
  const float pad_left = f.px(24.0F);
  const float pad_right = f.px(14.0F);
  const float pad_y = f.px(12.0F);
  const bool stacked = f.width_dp < kStackedMoodWidthDp;
  const bool fullscreen_button = f.pointer();

  const Styles styles = styles_for(f);
  const MoodText mood = mood_text(f);
  const float mood_line = f.line(styles.mood);
  const float detail_line = f.line(styles.detail);
  const float row =
      std::max({f.px(68.0F), name_block_height(f), stacked ? mood_line + detail_line : mood_line});
  const float height = 2.0F * pad_y + row;
  const float y = f.safe.y + f.safe.h - margin - height;

  f.add(
      fill_box("transport_dock", {x, y, panel_w, height}, f.theme.pane, f.px(f.theme.radius_bar)));

  // The mood button keeps its width while the countdown runs and when Stay changes its text.
  const float detail_w = std::max({measure_text(styles.detail, mood.detail, f.text),
                                   measure_text(styles.detail, kLongestCountdown, f.text),
                                   measure_text(styles.detail, kStaying, f.text)});
  const float mood_w_text = measure_text(styles.mood, mood.mood, f.text);
  const float chevron = f.px(kMoodGapDp + kChevronDp);
  const float separator = f.px(2.0F * kMoodGapDp + kDotDp);
  const float mood_w =
      std::ceil((stacked ? std::max(mood_w_text, detail_w) : mood_w_text + separator + detail_w) +
                chevron + f.px(24.0F));

  const float small = f.px(48.0F);
  const float skip = f.px(52.0F);
  const float stay = f.px(68.0F);
  const float skip_gap = f.px(f.width_dp < kStackedMoodWidthDp ? 4.0F : 12.0F);
  const float transport_w = 2.0F * (small + skip) + stay + 4.0F * skip_gap;
  const float right_w = mood_w + (fullscreen_button ? f.px(4.0F) + small : 0.0F);
  // Centered, unless the right group needs the room: then the name gets what is left.
  const float right_x = x + panel_w - pad_right - right_w;
  float bx = std::min(x + (panel_w - transport_w) * 0.5F, right_x - f.px(8.0F) - transport_w);

  const float row_y = y + pad_y;
  const auto centered = [&](float left, float side) {
    return Rect{left, row_y + (row - side) * 0.5F, side, side};
  };
  const float like_x = bx - f.px(12.0F) - small;
  const float name_x = x + pad_left;
  name_block(f, {name_x, row_y, std::max(0.0F, like_x - f.px(12.0F) - name_x), row});
  like_button(f, centered(like_x, small));
  icon_button(f, "presets_drawer", "Library", IconId::Grid, centered(bx, small), f.theme.ink,
              26.0F);
  bx += small + skip_gap;
  previous_button(f, centered(bx, skip));
  bx += skip + skip_gap;
  stay_button(f, centered(bx, stay));
  bx += stay + skip_gap;
  next_button(f, centered(bx, skip));
  bx += skip + skip_gap;
  icon_button(f, "more", "More", IconId::More, centered(bx, small), f.theme.ink, 26.0F);

  const float mood_h = std::max(small, stacked ? mood_line + detail_line : mood_line);
  const Rect mood_rect{right_x, row_y + (row - mood_h) * 0.5F, mood_w, mood_h};
  stacked ? mood_stacked(f, mood, mood_rect) : mood_inline(f, mood, mood_rect);
  rows = {{"favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"}};
  if (fullscreen_button) {
    bx = right_x + mood_w + f.px(4.0F);
    icon_button(f, "fullscreen", f.state.fullscreen ? "Leave full screen" : "Full screen",
                IconId::Fullscreen, centered(bx, small), f.theme.ink, 26.0F);
    rows.front().push_back("fullscreen");
  }
  return y;
}

// One labeled button of the TV panel: an icon and a word on a `raised` pill. It turns white with
// dark text while it has the focus (see `focus_fill`), and is outlined while on, like Stay.
struct TvControl {
  std::string id;
  std::string label;
  std::string accessible;
  IconId icon;
  bool on = false;
};

constexpr float kTvButtonHeightDp = 68.0F;
constexpr float kTvIconDp = 24.0F;
constexpr float kTvIconGapDp = 10.0F;

void tv_control(Frame& f, const TvControl& button, Rect rect, float pad) {
  const ColorRgba fg = f.theme.ink;
  WidgetBox box = button_box(button.id, button.accessible, rect, fg, rect.h * 0.5F);
  box.bg_rgba = f.theme.raised;
  if (button.on) {
    mark_on(f, box);
  }
  f.add(std::move(box));
  const float icon = f.px(kTvIconDp);
  const float text_x = rect.x + pad + icon + f.px(kTvIconGapDp);
  const float text_w = std::max(0.0F, rect.x + rect.w - pad - text_x);
  WidgetBox icon_widget =
      icon_box(button.id + "_icon", button.icon, {rect.x + pad, rect.y, icon, rect.h}, fg, icon);
  icon_widget.focus_owner = button.id;
  f.add(std::move(icon_widget));
  WidgetBox label = text_box(button.id + "_label", button.label, {text_x, rect.y, text_w, rect.h},
                             fg, TextStyle::TvButton, f.text);
  label.focus_owner = button.id;
  f.add(std::move(label));
}

// The TV panel: name, author, and the countdown on top, then one row of labeled buttons.
float layout_tv(Frame& f, FocusRows& rows) {
  const MoodText mood = mood_text(f);
  const float pad_x = f.px(36.0F);
  const float pad_top = f.px(26.0F);
  const float pad_bottom = f.px(28.0F);
  const float gap = f.px(18.0F);
  const float button_h = f.px(kTvButtonHeightDp);
  const float name_h = f.line(TextStyle::TvName);
  const float author_h = f.line(TextStyle::TvAuthor);
  const float head_h = name_h + author_h;
  const float height = pad_top + head_h + gap + button_h + pad_bottom;
  const Rect panel{f.safe.x, f.safe.y + f.safe.h - height, f.safe.w, height};
  f.add(fill_box("transport_dock", panel, f.theme.pane, f.px(f.theme.radius_tv)));

  // Time to the next change, on the right: ring, pool, and what happens next.
  const float inner_left = panel.x + pad_x;
  const float inner_right = panel.x + panel.w - pad_x;
  const float head_y = panel.y + pad_top;
  const float mid_y = head_y + head_h * 0.5F;
  const float ring = f.px(40.0F);
  const float detail_w =
      std::ceil(std::max({measure_text(TextStyle::TvAuthor, mood.detail, f.text),
                          measure_text(TextStyle::TvAuthor, kLongestCountdown, f.text),
                          measure_text(TextStyle::TvAuthor, kStaying, f.text)}));
  const float mood_w = std::ceil(measure_text(TextStyle::TvButton, mood.mood, f.text));
  const float text_gap = f.px(10.0F);
  float right = inner_right - detail_w;
  WidgetBox detail = text_box("mood_detail", mood.detail, {right, head_y, detail_w, head_h},
                              f.theme.ink_secondary, TextStyle::TvAuthor, f.text);
  detail.accessible_label = mood.spoken; // A screen reader leaves the running countdown out.
  f.add(std::move(detail));
  if (!mood.detail.empty()) {
    right -= text_gap + f.px(kDotDp);
    f.add(separator_dot(f, right, mid_y));
  }
  right -= text_gap + mood_w;
  f.add(text_box("mood_name", mood.mood, {right, head_y, mood_w, head_h}, f.theme.ink,
                 TextStyle::TvButton, f.text));
  right -= f.px(14.0F) + ring;
  WidgetBox ring_box =
      fill_box("stay_ring", {right, mid_y - ring * 0.5F, ring, ring}, {0, 0, 0, 0}, ring * 0.5F);
  ring_box.track_rgba = f.theme.line;
  ring_box.ring_px = f.px(5.0F);
  if (f.state.seconds_left && !f.state.locked) {
    ring_box.arc_rgba = f.theme.accent;
  }
  ring_box.passive = true;
  f.add(std::move(ring_box));

  const float name_w = std::max(0.0F, right - f.px(28.0F) - inner_left);
  f.add(text_box("preset_title", f.state.title, {inner_left, head_y, name_w, name_h}, f.theme.ink,
                 TextStyle::TvName, f.text));
  if (!f.state.author.empty()) {
    f.add(text_box("preset_author", f.state.author, {inner_left, head_y + name_h, name_w, author_h},
                   f.theme.ink_secondary, TextStyle::TvAuthor, f.text));
  }

  const bool held = f.state.locked;
  const std::vector<TvControl> buttons{
      {"favorite", "Like", f.state.liked ? "Remove like" : "Like",
       f.state.liked ? IconId::HeartFilled : IconId::Heart, f.state.liked},
      {"presets_drawer", "Library", "Library", IconId::Grid},
      {"prev", "Previous", "Previous visual", IconId::ChevronLeft},
      {"play_pause_lock", "Stay", held ? "Stop staying" : "Stay on this visual",
       held ? IconId::PinFilled : IconId::Pin, held},
      {"next", "Next", "Next visual", IconId::ChevronRight},
      {"more", "More", "More", IconId::More},
      {"mood", "Mood", mood_accessible_label(mood), IconId::Mood},
  };
  // Spread over the width: the pad shrinks before the words would not fit.
  const float inner_w = inner_right - inner_left;
  const float icon_block = f.px(kTvIconDp + kTvIconGapDp);
  std::vector<float> text_widths;
  float text_total = 0.0F;
  for (const TvControl& button : buttons) {
    text_widths.push_back(std::ceil(measure_text(TextStyle::TvButton, button.label, f.text)));
    text_total += text_widths.back();
  }
  const float count = static_cast<float>(buttons.size());
  const float min_gap = f.px(10.0F);
  const float fixed = count * icon_block + text_total + (count - 1.0F) * min_gap;
  const float pad = std::clamp((inner_w - fixed) / (2.0F * count), f.px(8.0F), f.px(26.0F));
  const float total = fixed + 2.0F * count * pad - (count - 1.0F) * min_gap;
  const float between = std::max(min_gap, (inner_w - total) / (count - 1.0F));
  const float row_y = panel.y + pad_top + head_h + gap;
  float x = inner_left;
  std::vector<std::string> row;
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const float width = 2.0F * pad + icon_block + text_widths[i];
    tv_control(f, buttons[i], {x, row_y, width, button_h}, pad);
    row.push_back(buttons[i].id);
    x += width + between;
  }
  rows = {std::move(row)};
  return panel.y;
}

} // namespace

float layout_controls(Frame& frame, FocusRows& rows) {
  switch (frame.form) {
  case FormFactor::Tv:
    return layout_tv(frame, rows);
  case FormFactor::Bar:
    return layout_bar(frame, rows);
  case FormFactor::WideDock:
  case FormFactor::Dock:
    break;
  }
  return layout_dock(frame, rows);
}

} // namespace spectrae::ui::detail
