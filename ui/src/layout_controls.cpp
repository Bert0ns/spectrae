#include "layout_parts.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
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
// Wide enough to keep Previous, Stay, and Next centered with music beside a one-line mood button.
constexpr float kStackedMoodBesideMusicWidthDp = 1440.0F;
constexpr float kMinBarNameDp = 110.0F;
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

// What the mood button says: the pool, and when it moves on. A screen reader hears `spoken`, which
// leaves out the countdown: it changes every second.
struct MoodText {
  std::string_view mood;
  std::string detail;
  std::string spoken;
};

MoodText mood_text(const Frame& f) {
  const UiState& state = f.state;
  const std::string_view pool = pool_label(state.pool, state.language);
  MoodText text{pool, "", f.tr(words::kPlaysNext, {pool})};
  if (state.locked) {
    text.detail = f.tr(words::kStaying);
    text.spoken = f.tr(words::kPlaysNextStaying, {pool});
  } else if (state.seconds_left) {
    text.detail = countdown_text(*state.seconds_left);
  }
  return text;
}

void icon_button(Frame& f, std::string id, const Phrase& label, IconId icon, Rect rect,
                 ColorRgba fg, float icon_dp, UiAction action, UiActionArgs args = {}) {
  WidgetBox box = button_box(std::move(id), std::string(f.tr(label)), rect, fg, rect.w * 0.5F);
  box.icon = icon;
  box.icon_px = f.px(icon_dp);
  box.action = action;
  box.action_args = std::move(args);
  f.add(std::move(box));
}

void like_button(Frame& f, Rect rect) {
  icon_button(f, "favorite", f.state.liked ? words::kRemoveLike : words::kLike,
              f.state.liked ? IconId::HeartFilled : IconId::Heart, rect, f.theme.ink, 28.0F,
              UiAction::ToggleFavorite);
  if (f.state.liked) {
    mark_on(f, f.result.widgets.back());
  }
}

constexpr float kHideGapDp = 12.0F; // Beside Like, so that a tap for one does not hit the other.

void hide_button(Frame& f, Rect rect) {
  icon_button(f, "hide", words::kHide, IconId::Hide, rect, f.theme.ink, 26.0F,
              UiAction::HideVisual);
}

void previous_button(Frame& f, Rect rect) {
  icon_button(f, "prev", words::kPreviousVisual, IconId::ChevronLeft, rect, f.theme.ink, 32.0F,
              UiAction::PrevPreset);
}

void next_button(Frame& f, Rect rect) {
  icon_button(f, "next", words::kNextVisual, IconId::ChevronRight, rect, f.theme.ink, 32.0F,
              UiAction::NextPreset);
}

// The ring fills with the time the visual has played. A held visual has a filled pin.
void stay_button(Frame& f, Rect rect) {
  const bool held = f.state.locked;
  WidgetBox box = button_box("play_pause_lock",
                             std::string(f.tr(held ? words::kStopStaying : words::kStayOnVisual)),
                             rect, f.theme.ink, rect.w * 0.5F);
  box.action = UiAction::ToggleLock;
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
  WidgetBox box =
      button_box("mood", text.spoken, rect, f.theme.ink, std::min(rect.h * 0.5F, f.px(24.0F)));
  box.action = UiAction::OpenScreen;
  box.action_args.screen = UiScreen::Mood;
  f.add(std::move(box));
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
  // Beside the music on a narrow screen the pool shrinks a little before it is cut.
  const float density = fit_density(styles.mood, text.mood, w, f.text, f.dp * 0.85F);
  add_mood_part(
      f, text_box("mood_name", text.mood, {x, top, w, mood_h}, f.theme.ink, styles.mood, density));
  if (!text.detail.empty()) {
    add_mood_part(f, text_box("mood_detail", text.detail, {x, top + mood_h, w, detail_h},
                              f.theme.ink_secondary, styles.detail, f.text));
  }
  // The chevron follows the longer text; the button itself keeps its width.
  const float text_w =
      std::min(w, std::ceil(std::max(measure_text(styles.mood, text.mood, density),
                                     measure_text(styles.detail, text.detail, f.text))));
  add_mood_part(f, icon_box("mood_chevron", IconId::ChevronUp,
                            {x + text_w + f.px(kMoodGapDp), rect.y, chevron, rect.h}, f.theme.ink,
                            chevron));
}

// The music controls: previous song, play or pause, next song. They act on another app, so they
// stay apart from the controls of the visual: smaller filled icons in the quieter ink, behind a
// divider.
constexpr float kMusicButtonDp = 48.0F;
constexpr float kMusicIconDp = 22.0F;
constexpr float kMusicLabelGapDp = 8.0F;
constexpr float kDividerGapDp = 8.0F; // On both sides of a vertical divider.

float divider_width(const Frame& f) {
  return std::max(1.0F, f.px(1.0F));
}

void divider(Frame& f, Rect rect) {
  WidgetBox line = fill_box("music_divider", rect, f.theme.line, 0.0F);
  line.passive = true;
  f.add(std::move(line));
}

float music_label_width(const Frame& f) {
  return std::ceil(measure_text(TextStyle::Secondary, f.tr(words::kMusic), f.text));
}

void music_label(Frame& f, Rect rect) {
  f.add(text_box("music_label", f.tr(words::kMusic), rect, f.theme.ink_secondary,
                 TextStyle::Secondary, f.text));
}

// The three buttons, side by side from `x`.
void music_buttons(Frame& f, float x, float mid_y, std::vector<std::string>& row) {
  const std::optional<bool> playing = f.state.music_playing;
  const float side = f.px(kMusicButtonDp);
  const auto add = [&](std::string id, const Phrase& label, IconId icon, UiAction action) {
    row.push_back(id);
    icon_button(f, std::move(id), label, icon, {x, mid_y - side * 0.5F, side, side},
                f.theme.ink_secondary, kMusicIconDp, action);
    x += side;
  };
  add("music_prev", words::kPreviousSong, IconId::SkipPrevious, UiAction::PreviousSong);
  if (!playing) {
    add("music_play_pause", words::kPlayOrPauseMusic, IconId::PlayPause, UiAction::PlayPauseMusic);
  } else if (*playing) {
    add("music_play_pause", words::kPauseMusic, IconId::Pause, UiAction::PlayPauseMusic);
  } else {
    add("music_play_pause", words::kPlayMusic, IconId::Play, UiAction::PlayPauseMusic);
  }
  add("music_next", words::kNextSong, IconId::SkipNext, UiAction::NextSong);
}

// What the group takes beside another one, its vertical divider included.
float music_inline_width(const Frame& f, bool labelled) {
  return divider_width(f) + f.px(2.0F * kDividerGapDp + 3.0F * kMusicButtonDp) +
         (labelled ? music_label_width(f) + f.px(kMusicLabelGapDp) : 0.0F);
}

// The group beside another one, from its divider at `x`, centered in the row at `y`.
void music_inline(Frame& f, float x, float y, float height, bool labelled,
                  std::vector<std::string>& row) {
  const float line_h = f.px(28.0F);
  x += f.px(kDividerGapDp);
  divider(f, {x, y + (height - line_h) * 0.5F, divider_width(f), line_h});
  x += divider_width(f) + f.px(kDividerGapDp);
  if (labelled) {
    const float label_w = music_label_width(f);
    music_label(f, {x, y, label_w, height});
    x += label_w + f.px(kMusicLabelGapDp);
  }
  music_buttons(f, x, y + height * 0.5F, row);
}

// Every layout shows, focuses, and reads its buttons in one order: Hide, Like, Library, Previous,
// Stay, Next, More, mood, the music controls, and on desktop Full screen. Hide is on the far side
// of Like, which stays in place when there is nothing to hide.

// Name, Hide, and Like, the row of buttons, and the mood button.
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
  // Music has a row of its own at the bottom; on a short screen it shares the row of the mood.
  const bool music = f.state.music_controls;
  const bool music_beside = music && is_short(f);
  const Styles styles = styles_for(f);
  const float mood_row =
      music_beside ? std::max(mood_h, f.line(styles.mood) + f.line(styles.detail)) : mood_h;
  const float music_gap = f.px(4.0F); // Above and below the divider.
  const float music_row =
      music && !music_beside ? 2.0F * music_gap + divider_width(f) + f.px(kMusicButtonDp) : 0.0F;
  const float height =
      pad_top + name_row + button_gap + button_row + mood_row + music_row + f.px(6.0F);
  const float y = f.safe.y + f.safe.h - f.px(wide ? 28.0F : 20.0F) - height;

  f.add(
      fill_box("transport_dock", {x, y, panel_w, height}, f.theme.pane, f.px(f.theme.radius_dock)));

  const float name_y = y + pad_top;
  const float like_x = x + panel_w - pad_x - like;
  const float name_x = x + pad_x + f.px(8.0F);
  const bool can_hide = f.state.can_hide;
  const float actions_x = can_hide ? like_x - f.px(kHideGapDp) - like : like_x;
  name_block(f, {name_x, name_y, actions_x - f.px(12.0F) - name_x, name_row});
  if (can_hide) {
    hide_button(f, {actions_x, name_y + (name_row - like) * 0.5F, like, like});
  }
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
  icon_button(f, "presets_drawer", words::kLibrary, IconId::Grid, slot(0), f.theme.ink, 26.0F,
              UiAction::OpenScreen, {.screen = UiScreen::Library});
  previous_button(f, slot(1));
  stay_button(f, slot(2));
  next_button(f, slot(3));
  icon_button(f, "more", words::kMore, IconId::More, slot(4), f.theme.ink, 26.0F,
              UiAction::OpenScreen, {.screen = UiScreen::Settings});

  rows = {{"favorite"}, {"presets_drawer", "prev", "play_pause_lock", "next", "more"}, {"mood"}};
  if (can_hide) {
    rows.front().insert(rows.front().begin(), "hide");
  }
  const float mood_y = row_y + button_row;
  if (music_beside) {
    const float music_w = music_inline_width(f, false);
    mood_stacked(f, mood_text(f), {x + pad_x, mood_y, inner - music_w, mood_row});
    music_inline(f, x + pad_x + inner - music_w, mood_y, mood_row, false, rows.back());
    return y;
  }
  mood_inline(f, mood_text(f), {x + pad_x, mood_y, inner, mood_h});
  if (music) {
    const float side = f.px(kMusicButtonDp);
    const float line_y = mood_y + mood_h + music_gap;
    const float music_y = line_y + divider_width(f) + music_gap;
    divider(f, {name_x, line_y, panel_w - 2.0F * (name_x - x), divider_width(f)});
    music_label(f, {name_x, music_y, music_label_width(f), side});
    rows.emplace_back();
    music_buttons(f, x + pad_x + inner - 3.0F * side, music_y + side * 0.5F, rows.back());
  }
  return y;
}

// One row: name, Hide, and Like, the dock's row of five, then mood, music, and on desktop Full
// screen. What leaves the name too little room, first the music and then the name itself, goes into
// a second row. The name goes there with the music too, where it has room to be read.
float layout_bar(Frame& f, FocusRows& rows) {
  const float margin = f.px(f.pointer() ? 28.0F : 14.0F);
  const float x = f.safe.x + margin;
  const float panel_w = f.safe.w - 2.0F * margin;
  const float pad_left = f.px(24.0F);
  const float pad_right = f.px(14.0F);
  const float pad_y = f.px(12.0F);
  const bool music = f.state.music_controls;
  const bool narrow = f.width_dp < kStackedMoodWidthDp;
  const bool stacked = narrow || (music && f.width_dp < kStackedMoodBesideMusicWidthDp);
  const bool fullscreen_button = f.pointer();

  const Styles styles = styles_for(f);
  const MoodText mood = mood_text(f);
  const float mood_line = f.line(styles.mood);
  const float detail_line = f.line(styles.detail);
  const float row =
      std::max({f.px(68.0F), name_block_height(f), stacked ? mood_line + detail_line : mood_line});
  // The mood button keeps its width while the countdown runs and when Stay changes its text.
  const float detail_w = std::max({measure_text(styles.detail, mood.detail, f.text),
                                   measure_text(styles.detail, kLongestCountdown, f.text),
                                   measure_text(styles.detail, f.tr(words::kStaying), f.text)});
  const float mood_w_text = measure_text(styles.mood, mood.mood, f.text);
  const float chevron = f.px(kMoodGapDp + kChevronDp);
  const float separator = f.px(2.0F * kMoodGapDp + kDotDp);
  const float natural_mood_w =
      std::ceil((stacked ? std::max(mood_w_text, detail_w) : mood_w_text + separator + detail_w) +
                chevron + f.px(24.0F));

  const float small = f.px(48.0F);
  const float skip = f.px(52.0F);
  const float stay = f.px(68.0F);
  const float skip_gap = f.px(narrow ? 4.0F : 12.0F);
  const float transport_w = 2.0F * (small + skip) + stay + 4.0F * skip_gap;
  // Music goes beside the mood while that leaves the name some room, else below in its own row.
  const float music_w =
      music ? music_inline_width(f, !narrow) + (fullscreen_button ? f.px(kDividerGapDp) : 0.0F)
            : 0.0F;
  const bool can_hide = f.state.can_hide;
  const float hide_part = can_hide ? small + f.px(kHideGapDp) : 0.0F;
  const float fullscreen_part = fullscreen_button ? f.px(4.0F) + small : 0.0F;
  const float name_room = panel_w - pad_left - pad_right - transport_w - small - hide_part -
                          f.px(32.0F) - natural_mood_w - fullscreen_part;
  // With Previous, Stay, and Next in the center the name ends sooner than the right group needs.
  const float centered_room =
      (panel_w - transport_w) * 0.5F - pad_left - f.px(24.0F) - small - hide_part;
  const bool name_crowded = std::min(name_room, centered_room) < f.px(kMinBarNameDp);
  const bool music_beside = music && !name_crowded && name_room - music_w >= f.px(kMinBarNameDp);
  const bool music_below = music && !music_beside;
  const bool name_below = name_crowded || music_below;
  // Without the name the buttons fill the row, and the mood shrinks if even that is not enough.
  const float mood_w =
      name_below ? std::min(natural_mood_w, panel_w - 2.0F * pad_right - fullscreen_part -
                                                f.px(20.0F) - transport_w - small - hide_part)
                 : natural_mood_w;
  const float mood_part = mood_w + fullscreen_part;
  const float right_w = mood_part + (music_beside ? music_w : 0.0F);

  const float second_row = music_below  ? small
                           : name_below ? std::max(small, name_block_height(f))
                                        : 0.0F;
  const float height = 2.0F * pad_y + row + second_row;
  const float y = f.safe.y + f.safe.h - margin - height;
  f.add(
      fill_box("transport_dock", {x, y, panel_w, height}, f.theme.pane, f.px(f.theme.radius_bar)));

  // Centered, unless the right group needs the room: then the name gets what is left.
  const float right_x = x + panel_w - pad_right - right_w;
  float bx = std::min(x + (panel_w - transport_w) * 0.5F, right_x - f.px(8.0F) - transport_w);

  const float row_y = y + pad_y;
  const auto centered = [&](float left, float side) {
    return Rect{left, row_y + (row - side) * 0.5F, side, side};
  };
  const float like_x = bx - f.px(12.0F) - small;
  const float name_x = x + pad_left;
  const float actions_x = like_x - hide_part;
  const float second_y = row_y + row + f.px(4.0F);
  const float music_label_w = music_label_width(f);
  const float music_buttons_w = f.px(3.0F * kMusicButtonDp);
  // At the right end of the second row.
  const float music_x =
      x + panel_w - pad_right - music_buttons_w - f.px(kMusicLabelGapDp) - music_label_w;
  if (name_below) {
    const float right = music_below ? music_x : x + panel_w - pad_left;
    // Large text is taller than the row of the music: it takes from the padding below it.
    const float name_h = name_block_height(f);
    const float top = std::max(row_y + row, second_y + (second_row - name_h) * 0.5F);
    name_block(f, {name_x, top, right - f.px(12.0F) - name_x, name_h});
  } else {
    name_block(f, {name_x, row_y, std::max(0.0F, actions_x - f.px(12.0F) - name_x), row});
  }
  if (can_hide) {
    hide_button(f, centered(actions_x, small));
  }
  like_button(f, centered(like_x, small));
  icon_button(f, "presets_drawer", words::kLibrary, IconId::Grid, centered(bx, small), f.theme.ink,
              26.0F, UiAction::OpenScreen, {.screen = UiScreen::Library});
  bx += small + skip_gap;
  previous_button(f, centered(bx, skip));
  bx += skip + skip_gap;
  stay_button(f, centered(bx, stay));
  bx += stay + skip_gap;
  next_button(f, centered(bx, skip));
  bx += skip + skip_gap;
  icon_button(f, "more", words::kMore, IconId::More, centered(bx, small), f.theme.ink, 26.0F,
              UiAction::OpenScreen, {.screen = UiScreen::Settings});

  const float mood_h = std::max(small, stacked ? mood_line + detail_line : mood_line);
  const Rect mood_rect{right_x, row_y + (row - mood_h) * 0.5F, mood_w, mood_h};
  stacked ? mood_stacked(f, mood, mood_rect) : mood_inline(f, mood, mood_rect);
  rows = {{"favorite", "presets_drawer", "prev", "play_pause_lock", "next", "more", "mood"}};
  if (can_hide) {
    rows.front().insert(rows.front().begin(), "hide");
  }
  bx = right_x + mood_w;
  if (music_beside) {
    music_inline(f, bx, row_y, row, !narrow, rows.front());
    bx += music_w;
  }
  if (fullscreen_button) {
    bx += f.px(4.0F);
    icon_button(f, "fullscreen", f.state.fullscreen ? words::kLeaveFullScreen : words::kFullScreen,
                IconId::Fullscreen, centered(bx, small), f.theme.ink, 26.0F,
                UiAction::ToggleFullscreen);
    rows.front().push_back("fullscreen");
  }
  if (music_below) {
    music_label(f, {music_x, second_y, music_label_w, second_row});
    rows.emplace_back();
    music_buttons(f, music_x + music_label_w + f.px(kMusicLabelGapDp), second_y + second_row * 0.5F,
                  rows.back());
  }
  return y;
}

// One labeled button of the TV panel: an icon and a word on a `raised` pill. It turns white with
// dark text while it has the focus (see `focus_fill`), and is outlined while on, like Stay.
struct TvControl {
  std::string id;
  std::string_view label; // Empty for a round button with only its icon.
  std::string accessible;
  IconId icon;
  UiAction action;
  UiActionArgs action_args{};
  bool on = false;
};

constexpr float kTvButtonHeightDp = 68.0F;
constexpr float kTvIconDp = 24.0F;
constexpr float kTvIconGapDp = 10.0F;
// The words of the row may shrink together from 26 dp to 22 dp.
constexpr float kTvSmallestText = 22.0F / 26.0F;

void tv_control(Frame& f, const TvControl& button, Rect rect, float pad, float text_density) {
  const ColorRgba fg = f.theme.ink;
  WidgetBox box = button_box(button.id, button.accessible, rect, fg, rect.h * 0.5F);
  box.bg_rgba = f.theme.raised;
  box.action = button.action;
  box.action_args = button.action_args;
  if (button.on) {
    mark_on(f, box);
  }
  if (button.label.empty()) {
    box.icon = button.icon;
    box.icon_px = f.px(30.0F);
    f.add(std::move(box));
    return;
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
                             fg, TextStyle::TvButton, text_density);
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
                          measure_text(TextStyle::TvAuthor, f.tr(words::kStaying), f.text)}));
  const float mood_w = std::ceil(measure_text(TextStyle::TvButton, mood.mood, f.text));
  const float text_gap = f.px(10.0F);
  float right = inner_right - detail_w;
  WidgetBox detail = text_box("mood_detail", mood.detail, {right, head_y, detail_w, head_h},
                              f.theme.ink_secondary, TextStyle::TvAuthor, f.text);
  if (!f.state.locked) {
    detail.focus_owner = "mood"; // A screen reader leaves the running countdown out.
  }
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
  if (f.state.can_hide && f.state.focused_id == "hide") {
    // The one button without a word says here what it does. A remote has no pointer for a tooltip.
    f.add(text_box("hide_hint", f.tr(words::kHide), {inner_left, head_y + name_h, name_w, author_h},
                   f.theme.ink, TextStyle::TvAuthor, f.text));
  } else if (!f.state.author.empty()) {
    f.add(text_box("preset_author", f.state.author, {inner_left, head_y + name_h, name_w, author_h},
                   f.theme.ink_secondary, TextStyle::TvAuthor, f.text));
  }

  const bool held = f.state.locked;
  std::vector<TvControl> buttons{
      {.id = "favorite",
       .label = f.tr(words::kLike),
       .accessible = std::string(f.tr(f.state.liked ? words::kRemoveLike : words::kLike)),
       .icon = f.state.liked ? IconId::HeartFilled : IconId::Heart,
       .action = UiAction::ToggleFavorite,
       .on = f.state.liked},
      {.id = "presets_drawer",
       .label = f.tr(words::kLibrary),
       .accessible = std::string(f.tr(words::kLibrary)),
       .icon = IconId::Grid,
       .action = UiAction::OpenScreen,
       .action_args = {.screen = UiScreen::Library}},
      {.id = "prev",
       .label = f.tr(words::kPrevious),
       .accessible = std::string(f.tr(words::kPreviousVisual)),
       .icon = IconId::ChevronLeft,
       .action = UiAction::PrevPreset},
      {.id = "play_pause_lock",
       .label = f.tr(words::kStay),
       .accessible = std::string(f.tr(held ? words::kStopStaying : words::kStayOnVisual)),
       .icon = held ? IconId::PinFilled : IconId::Pin,
       .action = UiAction::ToggleLock,
       .on = held},
      {.id = "next",
       .label = f.tr(words::kNext),
       .accessible = std::string(f.tr(words::kNextVisual)),
       .icon = IconId::ChevronRight,
       .action = UiAction::NextPreset},
      {.id = "more",
       .label = f.tr(words::kMore),
       .accessible = std::string(f.tr(words::kMore)),
       .icon = IconId::More,
       .action = UiAction::OpenScreen,
       .action_args = {.screen = UiScreen::Settings}},
      {.id = "mood",
       .label = f.tr(words::kMood),
       .accessible = mood.spoken,
       .icon = IconId::Mood,
       .action = UiAction::OpenScreen,
       .action_args = {.screen = UiScreen::Mood}},
  };
  const float round_w = f.state.can_hide ? button_h : 0.0F;
  if (f.state.can_hide) {
    buttons.insert(buttons.begin(), {.id = "hide",
                                     .label = "",
                                     .accessible = std::string(f.tr(words::kHide)),
                                     .icon = IconId::Hide,
                                     .action = UiAction::HideVisual});
  }
  // Spread over the width: the pad shrinks first, then the words, all by the same amount.
  const float inner_w = inner_right - inner_left;
  const float icon_block = f.px(kTvIconDp + kTvIconGapDp);
  const float count = static_cast<float>(buttons.size());
  const float labeled = f.state.can_hide ? count - 1.0F : count;
  const float min_gap = f.px(10.0F);
  const float min_pad = f.px(8.0F);
  float natural_text = 0.0F;
  for (const TvControl& button : buttons) {
    natural_text += measure_text(TextStyle::TvButton, button.label, f.text);
  }
  // `labeled` pixels less, for the widths rounded up below.
  const float text_room =
      inner_w - round_w - (count - 1.0F) * min_gap - labeled * (icon_block + 2.0F * min_pad + 1.0F);
  const float density = f.text * std::clamp(text_room / natural_text,
                                            std::min(1.0F, kTvSmallestText * f.dp / f.text), 1.0F);
  std::vector<float> text_widths;
  float text_total = 0.0F;
  for (const TvControl& button : buttons) {
    text_widths.push_back(std::ceil(measure_text(TextStyle::TvButton, button.label, density)));
    text_total += text_widths.back();
  }
  const float fixed = round_w + labeled * icon_block + text_total + (count - 1.0F) * min_gap;
  const float pad = std::clamp((inner_w - fixed) / (2.0F * labeled), min_pad, f.px(26.0F));
  const float total = fixed + 2.0F * labeled * pad - (count - 1.0F) * min_gap;
  const float between = std::max(min_gap, (inner_w - total) / (count - 1.0F));
  const float row_y = panel.y + pad_top + head_h + gap;
  float x = inner_left;
  std::vector<std::string> row;
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const float width =
        buttons[i].label.empty() ? round_w : 2.0F * pad + icon_block + text_widths[i];
    tv_control(f, buttons[i], {x, row_y, width, button_h}, pad, density);
    row.push_back(buttons[i].id);
    x += width + between;
  }
  rows = {std::move(row)};
  return panel.y;
}

} // namespace

float layout_controls(Frame& frame, FocusRows& rows) {
  if (frame.form == FormFactor::Tv) {
    return layout_tv(frame, rows);
  }
  const float top =
      frame.form == FormFactor::Bar ? layout_bar(frame, rows) : layout_dock(frame, rows);
  if (frame.result.input_mode == InputMode::Touch) {
    frame.result.drawer_rect = frame.result.widgets.front().rect; // The panel comes first.
  }
  return top;
}

} // namespace spectrae::ui::detail
