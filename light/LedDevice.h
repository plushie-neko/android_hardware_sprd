/*
 * Copyright (C) 2021-2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <string>
#include "IDumpable.h"

namespace aidl {
namespace android {
namespace hardware {
namespace light {

enum LightMode {
    STATIC,
    BREATH,
    TIMED,
};

class LedDevice : public IDumpable {
  public:
    LedDevice() = delete;
    explicit LedDevice(std::string name);

    std::string getName() const;
    bool exists() const;
    bool supportsBreath() const;
    bool supportsTimed() const;
    bool setBrightness(uint8_t value, LightMode mode = LightMode::STATIC, uint32_t flashOnMs = 0,
                       uint32_t flashOffMs = 0);
    void setIdx(int idx);
    void dump(int fd) const override;

  private:
    std::string mName;
    int mIdx = 0;
    std::string mBasePath;
    uint32_t mMaxBrightness = 255;
    std::string mBreathNode;
    bool mSupportsTimed = false;
    bool mSupportsPattern = false;
};

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
