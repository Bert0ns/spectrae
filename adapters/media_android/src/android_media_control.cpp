#include "adapters/media_android/android_media_control.hpp"

namespace spectrae::adapters::media_android {
namespace {

// Clears a pending Java exception: no other JNI work may follow one.
bool threw(JNIEnv* env) {
  if (!env->ExceptionCheck()) {
    return false;
  }
  env->ExceptionClear();
  return true;
}

// android.view.KeyEvent.KEYCODE_MEDIA_*.
jint media_key_code(ports::MediaCommand command) {
  switch (command) {
  case ports::MediaCommand::Previous:
    return 88;
  case ports::MediaCommand::PlayPause:
    return 85;
  case ports::MediaCommand::Next:
    return 87;
  }
  return 85;
}

} // namespace

AndroidMediaControl::AndroidMediaControl(JNIEnv* env, jobject context) {
  if (env->GetJavaVM(&vm_) != JNI_OK || env->PushLocalFrame(16) != 0) {
    (void)threw(env);
    return;
  }
  const auto connect = [&] {
    // The application context: the audio service would keep an activity alive.
    jmethodID get_app = env->GetMethodID(env->GetObjectClass(context), "getApplicationContext",
                                         "()Landroid/content/Context;");
    if (threw(env)) {
      return;
    }
    jobject app = env->CallObjectMethod(context, get_app);
    if (threw(env) || app == nullptr) {
      return;
    }
    jmethodID get_service = env->GetMethodID(env->GetObjectClass(app), "getSystemService",
                                             "(Ljava/lang/String;)Ljava/lang/Object;");
    if (threw(env)) {
      return;
    }
    jstring name = env->NewStringUTF("audio");
    if (threw(env)) {
      return;
    }
    jobject manager = env->CallObjectMethod(app, get_service, name);
    if (threw(env) || manager == nullptr) {
      return;
    }
    jclass manager_class = env->GetObjectClass(manager);
    is_music_active_ = env->GetMethodID(manager_class, "isMusicActive", "()Z");
    if (threw(env)) {
      return;
    }
    dispatch_ =
        env->GetMethodID(manager_class, "dispatchMediaKeyEvent", "(Landroid/view/KeyEvent;)V");
    if (threw(env)) {
      return;
    }
    jclass key_event = env->FindClass("android/view/KeyEvent");
    if (threw(env)) {
      return;
    }
    new_key_event_ = env->GetMethodID(key_event, "<init>", "(II)V");
    if (threw(env)) {
      return;
    }
    key_event_ = static_cast<jclass>(env->NewGlobalRef(key_event));
    if (key_event_ != nullptr) {
      audio_manager_ = env->NewGlobalRef(manager); // Last: it says that all the rest is there.
    }
  };
  connect();
  env->PopLocalFrame(nullptr);
}

AndroidMediaControl::~AndroidMediaControl() {
  if (JNIEnv* const jni = env()) {
    jni->DeleteGlobalRef(audio_manager_); // Null is fine.
    jni->DeleteGlobalRef(key_event_);
  }
}

JNIEnv* AndroidMediaControl::env() const {
  void* found = nullptr;
  if (vm_ == nullptr || vm_->GetEnv(&found, JNI_VERSION_1_6) != JNI_OK) {
    return nullptr;
  }
  return static_cast<JNIEnv*>(found);
}

void AndroidMediaControl::send(ports::MediaCommand command) {
  send_key(media_key_code(command));
}

void AndroidMediaControl::send_key(jint key_code) {
  JNIEnv* const jni = env();
  if (jni == nullptr || audio_manager_ == nullptr) {
    return;
  }
  for (const jint action : {0, 1}) { // KeyEvent.ACTION_DOWN, then ACTION_UP.
    jobject event = jni->NewObject(key_event_, new_key_event_, action, key_code);
    if (threw(jni)) {
      return;
    }
    jni->CallVoidMethod(audio_manager_, dispatch_, event);
    const bool failed = threw(jni);
    jni->DeleteLocalRef(event);
    if (failed) {
      return;
    }
  }
}

std::optional<bool> AndroidMediaControl::is_playing() {
  JNIEnv* const jni = env();
  if (jni == nullptr || audio_manager_ == nullptr) {
    return std::nullopt;
  }
  const jboolean active = jni->CallBooleanMethod(audio_manager_, is_music_active_);
  if (threw(jni)) {
    return std::nullopt;
  }
  return active == JNI_TRUE;
}

} // namespace spectrae::adapters::media_android
