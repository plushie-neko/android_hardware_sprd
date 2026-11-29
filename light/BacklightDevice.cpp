/*
 * Copyright (C) 2022-2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "BacklightDevice.h"

#define LOG_TAG "BacklightDevice"

#include <android-base/logging.h>
#include <fstream>
#include "Utils.h"

namespace aidl {
namespace android {
namespace hardware {
namespace light {

static const std::string kBacklightBasePath = "/sys/class/backlight/";
static const uint32_t kDefaultMaxBrightness = 255;
static const std::string kBrightnessNode = "brightness";
static const std::string kMaxBrightnessNode = "max_brightness";

BacklightDevice::BacklightDevice(std::string name)
    : mName(std::move(name)), mBasePath(kBacklightBasePath + mName + "/") {
    if (!readFromFile(mBasePath + kMaxBrightnessNode, mMaxBrightness) || mMaxBrightness == 0) {
        mMaxBrightness = kDefaultMaxBrightness;
    }
}

std::string BacklightDevice::getName() const {
    return mName;
}

bool BacklightDevice::exists() const {
    return std::ifstream(mBasePath + kBrightnessNode).good();
}

bool BacklightDevice::setBrightness(uint8_t value) {
    return writeToFile(mBasePath + kBrightnessNode, scaleBrightness(value, mMaxBrightness));
}

void BacklightDevice::dump(int fd) const {
    dprintf(fd, "Name: %s, exists: %d, base path: %s, max brightness: %u", mName.c_str(), exists(),
            mBasePath.c_str(), mMaxBrightness);
}

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
