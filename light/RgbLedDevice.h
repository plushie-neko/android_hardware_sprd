/*
 * Copyright (C) 2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "IDumpable.h"
#include "LedDevice.h"
#include "Utils.h"

namespace aidl {
namespace android {
namespace hardware {
namespace light {

class RgbLedDevice : public IDumpable {
  public:
    RgbLedDevice() = delete;
    RgbLedDevice(LedDevice red, LedDevice green, LedDevice blue, std::string rgbSyncNode);

    bool exists() const;
    bool supportsBreath() const;
    bool supportsTimed() const;
    bool supportsRgbSync() const;
    bool setBrightness(rgb color, LightMode mode = LightMode::STATIC, uint32_t flashOnMs = 0,
                       uint32_t flashOffMs = 0);
    void dump(int fd) const override;

    enum Color {
        NONE = 0,
        RED = 1 << 0,
        GREEN = 1 << 1,
        BLUE = 1 << 2,
        ALL = RED | GREEN | BLUE,
    };

  private:
    LedDevice mRed;
    LedDevice mGreen;
    LedDevice mBlue;
    std::string mRgbSyncNode;
    int mColors;
};

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
