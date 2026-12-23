#include "game/TextBox.h"

#include "game/Hooks.h"
#include "game/TextBoxDex.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace lamium::game::textbox {
namespace {

std::atomic<JavaVM *> gVm{nullptr};
std::mutex gMutex; // the class, the state and what the input method sent
jclass gClass = nullptr;
jobject gLoader = nullptr;
jmethodID gShow = nullptr, gSet = nullptr, gHide = nullptr;
bool gTried = false;
std::string gStatus = "输入法：未用过";
std::optional<std::string> gText;
std::atomic<bool> gDone{false};

// Java strings are UTF-16 (JNI's own UTF-8 is not quite UTF-8 for emoji, so it is not used).
std::u16string toUtf16(const std::string &s) {
  std::u16string out;
  for (std::size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    unsigned cp = 0xFFFD;
    std::size_t n = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 6 && i + 1 < s.size()) {
      cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      n = 2;
    } else if ((c >> 4) == 14 && i + 2 < s.size()) {
      cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
      n = 3;
    } else if ((c >> 3) == 30 && i + 3 < s.size()) {
      cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
      n = 4;
    }
    i += n;
    if (cp >= 0x10000 && cp <= 0x10FFFF) {
      cp -= 0x10000;
      out += char16_t(0xD800 + (cp >> 10));
      out += char16_t(0xDC00 + (cp & 0x3FF));
    } else {
      out += char16_t(cp > 0xFFFF ? 0xFFFD : cp);
    }
  }
  return out;
}

std::string toUtf8(const jchar *s, jsize n) {
  std::string out;
  for (jsize i = 0; i < n; i++) {
    unsigned cp = s[i];
    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      i++;
    } else if (cp >= 0xD800 && cp < 0xE000) {
      cp = 0xFFFD;
    }
    if (cp < 0x80) {
      out += char(cp);
    } else if (cp < 0x800) {
      out += char(0xC0 | (cp >> 6));
      out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += char(0xE0 | (cp >> 12));
      out += char(0x80 | ((cp >> 6) & 0x3F));
      out += char(0x80 | (cp & 0x3F));
    } else {
      out += char(0xF0 | (cp >> 18));
      out += char(0x80 | ((cp >> 12) & 0x3F));
      out += char(0x80 | ((cp >> 6) & 0x3F));
      out += char(0x80 | (cp & 0x3F));
    }
  }
  return out;
}

jstring newString(JNIEnv *env, const std::string &s) {
  const std::u16string w = toUtf16(s);
  return env->NewString(reinterpret_cast<const jchar *>(w.data()), jsize(w.size()));
}

// Called by Java on the UI thread.
void JNICALL onChanged(JNIEnv *env, jclass, jstring text) {
  if (!text) return;
  const jsize n = env->GetStringLength(text);
  const jchar *chars = env->GetStringChars(text, nullptr);
  if (!chars) return;
  guarded("打字", [&] {
    std::string s = toUtf8(chars, n);
    std::lock_guard lock(gMutex);
    gText = std::move(s);
  });
  env->ReleaseStringChars(text, chars);
}

void JNICALL onDone(JNIEnv *, jclass) { gDone = true; }

/** The current thread's JNIEnv, attached for the call if it was not (and detached again by the destructor). */
class Env {
public:
  Env() {
    JavaVM *vm = gVm.load();
    if (!vm) return;
    if (vm->GetEnv(reinterpret_cast<void **>(&mEnv), JNI_VERSION_1_6) == JNI_OK) return;
    mEnv = nullptr;
    if (vm->AttachCurrentThread(&mEnv, nullptr) == JNI_OK) {
      mVm = vm;
    } else {
      mEnv = nullptr;
    }
  }
  ~Env() {
    if (mVm) mVm->DetachCurrentThread();
  }
  Env(const Env &) = delete;
  Env &operator=(const Env &) = delete;
  JNIEnv *get() const { return mEnv; }

private:
  JavaVM *mVm = nullptr;
  JNIEnv *mEnv = nullptr;
};

bool failed(JNIEnv *env) {
  if (!env->ExceptionCheck()) return false;
  env->ExceptionClear();
  return true;
}

/** Loads the helper class once (gMutex held). */
bool load(JNIEnv *env) {
  if (gClass) return true;
  if (gTried) return false;
  gTried = true;
  gStatus = "输入法：Java 助手加载失败，用启动器的键盘";
  if (env->PushLocalFrame(16) != JNI_OK) return false;
  const auto done = [&](bool ok) {
    if (failed(env)) ok = false;
    env->PopLocalFrame(nullptr);
    return ok;
  };
  jbyteArray bytes = env->NewByteArray(jsize(sizeof(kDex)));
  if (!bytes || failed(env)) return done(false);
  env->SetByteArrayRegion(bytes, 0, jsize(sizeof(kDex)), reinterpret_cast<const jbyte *>(kDex));
  jclass bufferClass = env->FindClass("java/nio/ByteBuffer");
  if (!bufferClass || failed(env)) return done(false);
  jmethodID wrap = env->GetStaticMethodID(bufferClass, "wrap", "([B)Ljava/nio/ByteBuffer;");
  if (!wrap || failed(env)) return done(false);
  jobject buffer = env->CallStaticObjectMethod(bufferClass, wrap, bytes);
  if (!buffer || failed(env)) return done(false);
  jclass loaderClass = env->FindClass("java/lang/ClassLoader");
  if (!loaderClass || failed(env)) return done(false);
  jmethodID systemLoader = env->GetStaticMethodID(loaderClass, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
  jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
  if (!systemLoader || !loadClass || failed(env)) return done(false);
  jobject parent = env->CallStaticObjectMethod(loaderClass, systemLoader);
  if (failed(env)) return done(false);
  jclass memoryLoader = env->FindClass("dalvik/system/InMemoryDexClassLoader"); // Android 8 and later
  if (!memoryLoader || failed(env)) return done(false);
  jmethodID ctor = env->GetMethodID(memoryLoader, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
  if (!ctor || failed(env)) return done(false);
  jobject loader = env->NewObject(memoryLoader, ctor, buffer, parent);
  if (!loader || failed(env)) return done(false);
  jstring name = env->NewStringUTF("techki.TextBox");
  auto cls = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name));
  if (!cls || failed(env)) return done(false);
  static const JNINativeMethod kNatives[] = {
      {"changed", "(Ljava/lang/String;)V", reinterpret_cast<void *>(onChanged)},
      {"done", "()V", reinterpret_cast<void *>(onDone)},
  };
  if (env->RegisterNatives(cls, kNatives, 2) != JNI_OK || failed(env)) return done(false);
  jmethodID show = env->GetStaticMethodID(cls, "show", "(Ljava/lang/String;)Z");
  jmethodID set = env->GetStaticMethodID(cls, "set", "(Ljava/lang/String;)V");
  jmethodID hide = env->GetStaticMethodID(cls, "hide", "()V");
  if (!show || !set || !hide || failed(env)) return done(false);
  gClass = static_cast<jclass>(env->NewGlobalRef(cls));
  gLoader = env->NewGlobalRef(loader);
  gShow = show;
  gSet = set;
  gHide = hide;
  gStatus = "输入法：用系统里选的输入法";
  return done(true);
}

} // namespace

void setJavaVm(JavaVM *vm) { gVm = vm; }

bool show(const std::string &text) {
  Env e;
  JNIEnv *env = e.get();
  if (!env) {
    std::lock_guard lock(gMutex);
    gStatus = "输入法：没有 Java 环境，用启动器的键盘";
    return false;
  }
  std::lock_guard lock(gMutex);
  if (!load(env)) return false;
  gText.reset();
  gDone = false;
  jstring s = newString(env, text);
  const bool ok = s && !failed(env) && env->CallStaticBooleanMethod(gClass, gShow, s) == JNI_TRUE && !failed(env);
  if (s) env->DeleteLocalRef(s);
  if (!ok) gStatus = "输入法：找不到游戏的界面，用启动器的键盘";
  return ok;
}

void set(const std::string &text) {
  Env e;
  JNIEnv *env = e.get();
  if (!env) return;
  std::lock_guard lock(gMutex);
  if (!gClass) return;
  jstring s = newString(env, text);
  if (s && !failed(env)) env->CallStaticVoidMethod(gClass, gSet, s);
  failed(env);
  if (s) env->DeleteLocalRef(s);
}

void hide() {
  Env e;
  JNIEnv *env = e.get();
  if (!env) return;
  std::lock_guard lock(gMutex);
  if (!gClass) return;
  env->CallStaticVoidMethod(gClass, gHide);
  failed(env);
  gText.reset();
  gDone = false;
}

std::optional<std::string> takeText() {
  std::lock_guard lock(gMutex);
  return std::exchange(gText, std::nullopt);
}

bool takeDone() { return gDone.exchange(false); }

std::string status() {
  std::lock_guard lock(gMutex);
  return gStatus;
}

} // namespace lamium::game::textbox
