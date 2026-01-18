/*
 * Copyright (C) 2021 The Android Open Source Project
 * Copyright (C) 2022 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/binder_interface_utils.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <health-impl/Health.h>
#include <health/utils.h>
#include <stdarg.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <string>

#ifndef CHARGER_FORCE_NO_UI
#define CHARGER_FORCE_NO_UI 0
#endif

#if !CHARGER_FORCE_NO_UI
#include <health-impl/ChargerUtils.h>
#endif

using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::Health;

#if !CHARGER_FORCE_NO_UI
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
#endif

static constexpr const char* gInstanceName = "default";
static constexpr std::string_view gChargerArg{"--charger"};

#if !CHARGER_FORCE_NO_UI && !defined(__ANDROID_RECOVERY__)
namespace {

std::atomic<bool> gInChargerMode{false};

constexpr const char* kMiDispBacklightPath = "/sys/class/mi_display/disp-DSI-0/backlight";
constexpr const char* kLedsBacklightPath = "/sys/class/leds/lcd-backlight/brightness";
constexpr const char* kLedsMaxBacklightPath = "/sys/class/leds/lcd-backlight/max_brightness";
constexpr const char* kMiDispDefaultBrightness = "1024";

void SetChargerBacklight(bool on) {
    if (access(kMiDispBacklightPath, W_OK) == 0) {
        if (!android::base::WriteStringToFile(on ? kMiDispDefaultBrightness : "0",
                                              kMiDispBacklightPath)) {
            PLOG(WARNING) << "Failed to write " << kMiDispBacklightPath;
        }
        return;
    }

    if (access(kLedsBacklightPath, W_OK) != 0) {
        return;
    }

    if (!on) {
        if (!android::base::WriteStringToFile("0", kLedsBacklightPath)) {
            PLOG(WARNING) << "Failed to write 0 to " << kLedsBacklightPath;
        }
        return;
    }

    int max_brightness = 255;
    std::string max_str;
    if (android::base::ReadFileToString(kLedsMaxBacklightPath, &max_str)) {
        int parsed = 0;
        if (android::base::ParseInt(android::base::Trim(max_str), &parsed) && parsed > 0) {
            max_brightness = parsed;
        }
    }
    int target = std::max(1, max_brightness / 4);
    std::string target_str = std::to_string(target);

    std::string cur_str;
    if (android::base::ReadFileToString(kLedsBacklightPath, &cur_str) &&
        android::base::Trim(cur_str) == target_str) {
        if (!android::base::WriteStringToFile("0", kLedsBacklightPath)) {
            PLOG(WARNING) << "Failed to reset " << kLedsBacklightPath;
        }
    }
    if (!android::base::WriteStringToFile(target_str, kLedsBacklightPath)) {
        PLOG(WARNING) << "Failed to write " << target_str << " to " << kLedsBacklightPath;
    }
}

}  // namespace

extern "C" {

int __real_ioctl(int fd, int request, ...);

__attribute__((used)) int __wrap_ioctl(int fd, int request, ...) {
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);

    if (gInChargerMode.load(std::memory_order_relaxed) &&
        static_cast<unsigned int>(request) ==
                static_cast<unsigned int>(DRM_IOCTL_MODE_SETCRTC) &&
        arg != nullptr) {
        const auto* crtc = static_cast<const struct drm_mode_crtc*>(arg);
        if (crtc->fb_id == 0) {
            SetChargerBacklight(false);
            return __real_ioctl(fd, request, arg);
        }
        int ret = __real_ioctl(fd, request, arg);
        if (ret == 0) {
            usleep(20000);
            SetChargerBacklight(true);
        }
        return ret;
    }

    return __real_ioctl(fd, request, arg);
}

}  // extern "C"
#endif

#if !CHARGER_FORCE_NO_UI
namespace aidl::android::hardware::health {
class ChargerCallbackImpl : public ChargerCallback {
  public:
    using ChargerCallback::ChargerCallback;
    bool ChargerEnableSuspend() override { return true; }
};
}  // namespace aidl::android::hardware::health
#endif

int main(int argc, char** argv) {
#ifdef __ANDROID_RECOVERY__
    android::base::InitLogging(argv, android::base::KernelLogger);
#endif

    // make a default health service
    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<Health>(gInstanceName, std::move(config));

    if (argc >= 2 && argv[1] == gChargerArg) {
#if !CHARGER_FORCE_NO_UI
#if !defined(__ANDROID_RECOVERY__)
        gInChargerMode.store(true, std::memory_order_relaxed);
#endif
        // If charger shouldn't have UI for your device, simply drop the line below
        // for your service implementation. This corresponds to
        // ro.charger.no_ui=true
        return ChargerModeMain(
                binder,
                std::make_shared<aidl::android::hardware::health::ChargerCallbackImpl>(binder));
#endif

        LOG(INFO) << "Starting charger mode without UI.";
    } else {
        LOG(INFO) << "Starting health HAL.";
    }

    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
