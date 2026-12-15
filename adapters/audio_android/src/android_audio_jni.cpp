// JNI bridge for io.github.bert0ns.spectrae.AudioCapture, compiled only for Android.
//
// The jlong handle is an AndroidAudioSource*. The native host reads from the same pointer, so call
// nativeDestroy only after the capture thread and the render loop have both stopped using it.

#include "adapters/audio_android/android_audio_source.hpp"

#include <jni.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using spectrae::adapters::audio_android::AndroidAudioConfig;
using spectrae::adapters::audio_android::AndroidAudioSource;
using spectrae::adapters::audio_android::AndroidCaptureMode;

AndroidAudioSource* source_from(jlong handle) {
  return reinterpret_cast<AndroidAudioSource*>(static_cast<std::intptr_t>(handle));
}

// Elements to copy from a Java array: `count` as returned by AudioRecord.read(), which is negative
// on error, clamped to the array length.
jsize clamped_count(JNIEnv* env, jarray array, jint count) {
  if (array == nullptr || count <= 0) {
    return 0;
  }
  const jsize length = env->GetArrayLength(array);
  return count < length ? count : length;
}

} // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativeCreate(JNIEnv*, jobject,
                                                                                  jint sample_rate,
                                                                                  jint channels) {
  AndroidAudioConfig config;
  config.sample_rate = sample_rate > 0 ? static_cast<std::uint32_t>(sample_rate) : 0U;
  config.channels = channels > 0 ? static_cast<std::uint32_t>(channels) : 0U;
  try {
    return static_cast<jlong>(reinterpret_cast<std::intptr_t>(new AndroidAudioSource(config)));
  } catch (...) {
    return 0;
  }
}

JNIEXPORT void JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativeDestroy(JNIEnv*, jobject,
                                                                                  jlong handle) {
  delete source_from(handle);
}

// The push functions copy into a per-thread buffer, which allocates only when a block grows.

JNIEXPORT jint JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativePushPcmF32(
    JNIEnv* env, jobject, jlong handle, jfloatArray samples, jint count) {
  AndroidAudioSource* source = source_from(handle);
  const jsize size = clamped_count(env, samples, count);
  if (source == nullptr || size == 0) {
    return 0;
  }
  thread_local std::vector<jfloat> buffer;
  buffer.resize(static_cast<std::size_t>(size));
  env->GetFloatArrayRegion(samples, 0, size, buffer.data());
  return static_cast<jint>(source->push_pcm_f32(buffer));
}

JNIEXPORT jint JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativePushPcmI16(
    JNIEnv* env, jobject, jlong handle, jshortArray samples, jint count) {
  AndroidAudioSource* source = source_from(handle);
  const jsize size = clamped_count(env, samples, count);
  if (source == nullptr || size == 0) {
    return 0;
  }
  thread_local std::vector<std::int16_t> buffer;
  buffer.resize(static_cast<std::size_t>(size));
  env->GetShortArrayRegion(samples, 0, size, reinterpret_cast<jshort*>(buffer.data()));
  return static_cast<jint>(source->push_pcm_i16(buffer));
}

JNIEXPORT jint JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativePushVisualizerU8(
    JNIEnv* env, jobject, jlong handle, jbyteArray waveform) {
  AndroidAudioSource* source = source_from(handle);
  if (source == nullptr || waveform == nullptr) {
    return 0;
  }
  const jsize size = env->GetArrayLength(waveform);
  thread_local std::vector<std::uint8_t> buffer;
  buffer.resize(static_cast<std::size_t>(size));
  env->GetByteArrayRegion(waveform, 0, size, reinterpret_cast<jbyte*>(buffer.data()));
  return static_cast<jint>(source->push_visualizer_u8(buffer));
}

JNIEXPORT void JNICALL Java_io_github_bert0ns_spectrae_AudioCapture_nativeSetMode(
    JNIEnv* env, jobject, jlong handle, jint mode, jstring reason) {
  AndroidAudioSource* source = source_from(handle);
  if (source == nullptr || mode < static_cast<jint>(AndroidCaptureMode::None) ||
      mode > static_cast<jint>(AndroidCaptureMode::Microphone)) {
    return;
  }
  std::string text;
  if (reason != nullptr) {
    if (const char* chars = env->GetStringUTFChars(reason, nullptr)) {
      text = chars;
      env->ReleaseStringUTFChars(reason, chars);
    }
  }
  source->set_capture_mode(static_cast<AndroidCaptureMode>(mode), std::move(text));
}

} // extern "C"
