#pragma once

#include "ports/i_media_control.hpp"

#include <jni.h>

namespace spectrae::adapters::media_android {

// Sends media keys through AudioManager.dispatchMediaKeyEvent, which needs no permission: Android
// hands them to the app that played last. Use it on threads attached to the Java VM.
class AndroidMediaControl final : public ports::IMediaControl {
public:
  // `context` is any android.content.Context. If the audio service cannot be reached, commands do
  // nothing.
  AndroidMediaControl(JNIEnv* env, jobject context);
  ~AndroidMediaControl() override;
  AndroidMediaControl(const AndroidMediaControl&) = delete;
  AndroidMediaControl& operator=(const AndroidMediaControl&) = delete;

  void send(ports::MediaCommand command) override;
  // Sends the media key `key_code` (android.view.KeyEvent.KEYCODE_*) on as it came.
  void send_key(jint key_code);
  // AudioManager.isMusicActive(): any app that plays on the music stream counts.
  [[nodiscard]] std::optional<bool> is_playing() override;

private:
  [[nodiscard]] JNIEnv* env() const;

  JavaVM* vm_ = nullptr;
  jobject audio_manager_ = nullptr; // Global references.
  jclass key_event_ = nullptr;
  jmethodID new_key_event_ = nullptr;
  jmethodID dispatch_ = nullptr;
  jmethodID is_music_active_ = nullptr;
};

} // namespace spectrae::adapters::media_android
