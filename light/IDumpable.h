/*
 * Copyright (C) 2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

namespace aidl {
namespace android {
namespace hardware {
namespace light {

class IDumpable {
  public:
    virtual ~IDumpable() = default;
    virtual void dump(int fd) const = 0;
};

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
