/*
 * Copyright (C) 2021-2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Lights.h"

#define LOG_TAG "Lights"

#include <algorithm>
#include <android-base/logging.h>
#include "Utils.h"

namespace aidl {
namespace android {
namespace hardware {
namespace light {

#define AutoHwLight(light) \
    { .id = static_cast<int32_t>(light), .ordinal = 0, .type = light }

Lights::Lights() {
    if (mDevices.hasBacklightDevices()) {
        mLights.push_back(AutoHwLight(LightType::BACKLIGHT));
    }
    if (mDevices.hasButtonDevices()) {
        mLights.push_back(AutoHwLight(LightType::BUTTONS));
    }
    if (mDevices.hasNotificationDevices()) {
        mLights.push_back(AutoHwLight(LightType::BATTERY));
        mLights.push_back(AutoHwLight(LightType::NOTIFICATIONS));
        mLights.push_back(AutoHwLight(LightType::ATTENTION));
    }
}

ndk::ScopedAStatus Lights::setLightState(int32_t id, const HwLightState& state) {
    const bool supported = std::any_of(mLights.begin(), mLights.end(),
                                       [id](const HwLight& light) { return light.id == id; });
    if (!supported) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    rgb color(state.color);
    LightType type = static_cast<LightType>(id);
    switch (type) {
        case LightType::BACKLIGHT:
            mDevices.setBacklightColor(color);
            break;
        case LightType::BUTTONS:
            mDevices.setButtonsColor(color);
            break;
        case LightType::BATTERY: {
            std::lock_guard<std::mutex> lock(mLedMutex);
            mLastBatteryState = state;
            updateNotificationColor();
            break;
        }
        case LightType::NOTIFICATIONS: {
            std::lock_guard<std::mutex> lock(mLedMutex);
            mLastNotificationsState = state;
            updateNotificationColor();
            break;
        }
        case LightType::ATTENTION: {
            std::lock_guard<std::mutex> lock(mLedMutex);
            mLastAttentionState = state;
            updateNotificationColor();
            break;
        }
        default:
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Lights::getLights(std::vector<HwLight>* _aidl_return) {
    for (const auto& light : mLights) {
        _aidl_return->push_back(light);
    }
    return ndk::ScopedAStatus::ok();
}

binder_status_t Lights::dump(int fd, const char** /*args*/, uint32_t /*numArgs*/) {
    dprintf(fd, "Lights AIDL (sprd):\n");
    for (const auto& light : mLights) {
        dprintf(fd, "- %d: LightType::%s\n", light.id, toString(light.type).c_str());
    }
    dprintf(fd, "\nDevices:\n");
    mDevices.dump(fd);
    return STATUS_OK;
}

void Lights::updateNotificationColor() {
    bool isBatteryLit = rgb(mLastBatteryState.color).isLit();
    bool isAttentionLit = rgb(mLastAttentionState.color).isLit();
    bool isNotificationsLit = rgb(mLastNotificationsState.color).isLit();

    const HwLightState state = isNotificationsLit ? mLastNotificationsState
                               : isAttentionLit   ? mLastAttentionState
                               : isBatteryLit     ? mLastBatteryState
                                                  : HwLightState();
    rgb color(state.color);
    LightMode lightMode = LightMode::STATIC;
    switch (state.flashMode) {
        case FlashMode::TIMED:
            lightMode = LightMode::TIMED;
            break;
        case FlashMode::HARDWARE:
            lightMode = LightMode::BREATH;
            break;
        case FlashMode::NONE:
        default:
            lightMode = LightMode::STATIC;
            break;
    }
    mDevices.setNotificationColor(color, lightMode, state.flashOnMs, state.flashOffMs);
}

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
