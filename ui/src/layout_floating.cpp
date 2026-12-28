#include "layout_parts.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

// What floats over the screens: the performance readout, the heart, messages, and tooltips.
namespace spectrae::ui::detail {
namespace {

std::string tooltip_text(const Frame& f, const WidgetBox& widget) {
  const std::string_view id = widget.id;
  const std::string_view key = id == "prev"              ? f.tr(words::kKeyLeft)
                               : id == "next"            ? f.tr(words::kKeyRight)
                               : id == "play_pause_lock" ? "L"
                               : id == "favorite"        ? "V"
                               : id == "presets_drawer"  ? "D"
                               : id == "mood"            ? "M"
                               : id == "fullscreen"      ? "F"
                               : id == "close"           ? "Esc"
                               : id == "more"            ? "S"
                               : id == "hide"            ? "B"
                               : id == "undo"            ? "Z"
                                                         : "";
  const std::string_view text = id == "mood"           ? f.tr(words::kWhatPlaysNext)
                                : widget.label.empty() ? std::string_view(widget.accessible_label)
                                                       : std::string_view(widget.label);
  return text.empty() || key.empty() ? std::string(text) : f.tr(words::kTooltipKey, {text, key});
}

const Phrase& sound_source_name(SoundSource source) {
  switch (source) {
  case SoundSource::Microphone:
    return words::kSourceMicrophone;
  case SoundSource::DemoBeat:
    return words::kSourceDemo;
  case SoundSource::AudioFile:
    return words::kSourceFile;
  case SoundSource::System:
    return words::kSourceSystem;
  case SoundSource::None:
    break;
  }
  return words::kSourceNone;
}

} // namespace

SoundSource sound_source(std::string_view label) {
  const auto has = [label](std::string_view word) {
    return label.find(word) != std::string_view::npos;
  };
  if (has("MICROPHONE")) {
    return SoundSource::Microphone;
  }
  if (has("SYNTHETIC")) {
    return SoundSource::DemoBeat;
  }
  if (has(".WAV")) {
    return SoundSource::AudioFile;
  }
  if (has("PULSE") || has("WASAPI") || has("VISUALIZER")) {
    return SoundSource::System;
  }
  return SoundSource::None;
}

std::string format_performance_line(const UiState& state) {
  char number[16];
  std::snprintf(number, sizeof(number), "%.2f", static_cast<double>(state.internal_scale));
  std::string scale = number;
  if (const std::size_t point = scale.find('.'); point != std::string::npos) {
    scale.replace(point, 1U, words::kDecimalPoint.in(state.language));
  }
  return words::kPerformanceLine.in(
      state.language,
      {std::to_string(std::lround(state.fps)), scale,
       sound_source_name(sound_source(state.audio_source_label)).in(state.language)});
}

void layout_performance(Frame& f) {
  const UiState& state = f.state;
  if (!state.show_performance || is_sheet(state.screen)) {
    return;
  }
  const std::string text = format_performance_line(state);
  const float margin = f.form == FormFactor::Tv ? 0.0F : f.px(12.0F);
  const TextStyle style = f.form == FormFactor::Tv ? TextStyle::TvCardName : TextStyle::Secondary;
  const float pad = f.px(12.0F);
  const float room = std::max(0.0F, f.safe.w - 2.0F * margin - 2.0F * pad);
  const float width = std::min(room, std::ceil(measure_text(style, text, f.text)));
  const float height = f.line(style) + f.px(12.0F);
  const Rect pane{f.safe.x + margin, f.safe.y + margin, width + 2.0F * pad, height};
  f.add(fill_box("perf_pill", pane, f.theme.pane, height * 0.5F));
  f.add(text_box("perf_text", text, {pane.x + pad, pane.y, width, pane.h}, f.theme.ink_secondary,
                 style, f.text));
}

namespace {

TextStyle message_style(const Frame& f) {
  return f.form == FormFactor::Tv ? TextStyle::TvButton : TextStyle::Label;
}

} // namespace

float message_height(const Frame& f) {
  return std::max(f.px(f.form == FormFactor::Tv ? 64.0F : 52.0F), f.line(message_style(f)));
}

void layout_heart(Frame& f, float message_bottom) {
  if (!f.state.heart) {
    return;
  }
  // Centered, unless the message or the panel needs the room: then it moves up.
  const float lowest = f.state.message == UiMessage::None
                           ? message_bottom
                           : message_bottom - message_height(f) - f.px(12.0F);
  const float side =
      std::max(0.0F, std::min({f.px(120.0F), f.safe.w, f.safe.h, lowest - f.safe.y}));
  const float y = std::max(f.safe.y, std::min(f.safe.y + (f.safe.h - side) * 0.5F, lowest - side));
  WidgetBox heart =
      icon_box("heart", IconId::HeartFilled, {f.safe.x + (f.safe.w - side) * 0.5F, y, side, side},
               f.theme.ink, side * 0.8F);
  heart.outline_rgba = f.theme.solid;
  heart.outline_px = f.px(3.0F);
  f.add(std::move(heart));
}

void layout_message(Frame& f, Rect area, float bottom, bool on_sheet, FocusRows& rows) {
  const bool undo = offers_undo(f.state.message);
  const std::string_view text = message_text(f.state, f.result.input_mode);
  if (text.empty()) {
    return;
  }
  const TextStyle style = message_style(f);
  const float pad = f.px(20.0F);
  const float height = message_height(f);
  const float room = std::max(0.0F, area.w - f.px(16.0F));
  const float undo_w =
      undo ? std::max(f.px(64.0F),
                      std::ceil(measure_text(style, f.tr(words::kUndo), f.text)) + 2.0F * pad)
           : 0.0F;
  // The focus outline around Undo, always shown on TV, stands clear of the words.
  const float undo_gap = undo && f.form == FormFactor::Tv ? f.px(12.0F) : 0.0F;
  const float text_room = std::max(0.0F, room - undo_w - undo_gap - (undo ? pad : 2.0F * pad));
  // A long message shrinks before it is cut, on TV from its larger size. A name, which can be any
  // length, is cut there instead of getting hard to read.
  const bool shrinks_on_tv = f.form == FormFactor::Tv && f.state.message != UiMessage::Hidden;
  const float smallest = std::min(f.dp, f.text) * (shrinks_on_tv ? 0.7F : 1.0F);
  const float density = fit_density(style, text, text_room, f.text, smallest);
  const float text_w = std::min(text_room, std::ceil(measure_text(style, text, density)));
  const float width = text_w + (undo ? pad + undo_gap + undo_w : 2.0F * pad);
  const float clamped_bottom = std::max(area.y + height, bottom);
  const Rect pane{area.x + (area.w - width) * 0.5F, clamped_bottom - height, width, height};
  WidgetBox panel = fill_box("message", pane, f.theme.pane, f.px(f.theme.radius_panel));
  if (on_sheet) {
    // Over the rows of a list: they neither show through nor take its taps.
    f.add(fill_box("message_back", pane, f.theme.solid, f.px(f.theme.radius_panel)));
    panel.bg_rgba = f.theme.raised;
    panel.passive = false;
  }
  f.add(std::move(panel));
  f.add(text_box("message_text", text, {pane.x + pad, pane.y, text_w, height}, f.theme.ink, style,
                 density));
  if (undo) {
    WidgetBox button =
        text_box("undo", f.tr(words::kUndo), {pane.x + pane.w - undo_w, pane.y, undo_w, height},
                 f.theme.accent_text, style, f.text, true);
    button.passive = false;
    button.focusable = true;
    button.touch_target = true;
    button.focus_fill = true;
    button.corner_radius = f.px(f.theme.radius_panel);
    button.action = UiAction::Undo;
    f.add(std::move(button));
    if (f.state.screen == UiScreen::Library) {
      // The library links its widgets itself: Undo is left of the cards and above Close.
      std::vector<FocusLink>& links = f.result.focus_links;
      for (FocusLink& link : links) {
        if (link.from == "close") {
          link.up = "undo";
        } else if (link.left.empty()) {
          link.left = "undo";
        }
      }
      links.push_back(
          {.from = "undo", .down = "close", .right = std::string(f.result.initial_focus_id)});
      return;
    }
    // Beside the row it came from, so a remote keeps its place in Settings, or beside the next one
    // while that has no button; else above all.
    const auto row_of = [&rows](std::string_view id) {
      return std::find_if(rows.begin(), rows.end(),
                          [id](const auto& row) { return row.front() == id; });
    };
    auto origin = row_of("settings_restore_hidden");
    if (origin == rows.end()) {
      origin = row_of("settings_performance");
    }
    if (origin != rows.end()) {
      origin->insert(origin->begin(), "undo");
    } else {
      rows.insert(rows.begin(), {"undo"});
    }
    if (f.state.screen == UiScreen::None) {
      f.result.initial_focus_id = "undo";
    }
  }
}

void layout_tooltip(Frame& f) {
  if (!f.state.tooltip) {
    return;
  }
  const auto& widgets = f.result.widgets;
  const auto it = std::find_if(widgets.begin(), widgets.end(), [&](const WidgetBox& w) {
    return !w.passive && w.focusable && w.id == f.state.hovered_id;
  });
  if (it == widgets.end()) {
    return;
  }
  const std::string text = tooltip_text(f, *it);
  if (text.empty()) {
    return;
  }
  const Rect target = it->rect;
  const float pad = f.px(10.0F);
  const float height = f.line(TextStyle::Secondary) + f.px(12.0F);
  const float text_w = std::min(std::max(0.0F, f.safe.w - 2.0F * pad),
                                std::ceil(measure_text(TextStyle::Secondary, text, f.text)));
  const float width = text_w + 2.0F * pad;
  const float x = std::clamp(target.x + (target.w - width) * 0.5F, f.safe.x,
                             std::max(f.safe.x, f.safe.x + f.safe.w - width));
  const float above = target.y - f.px(8.0F) - height;
  const float y = above >= f.safe.y ? above : target.y + target.h + f.px(8.0F);
  f.add(fill_box("tooltip", {x, y, width, height}, f.theme.pane, f.px(8.0F)));
  f.add(text_box("tooltip_text", text, {x + pad, y, text_w, height}, f.theme.ink,
                 TextStyle::Secondary, f.text));
}

} // namespace spectrae::ui::detail
