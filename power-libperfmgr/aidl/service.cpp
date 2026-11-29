/*
 * Copyright (C) 2020 The Android Open Source Project
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "android.hardware.power-service.sprd-libperfmgr"

#include "Power.h"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>

using aidl::android::hardware::power::impl::sprd::Power;
using ::android::perfmgr::HintManager;

constexpr std::string_view kPowerHalInitProp("vendor.powerhal.init");
constexpr std::string_view kConfigProperty("vendor.powerhal.config");
constexpr std::string_view kConfigDefaultFileName("powerhint.json");

int main() {
    const std::string config_path =
            "/vendor/etc/" +
            android::base::GetProperty(kConfigProperty.data(), kConfigDefaultFileName.data());
    LOG(INFO) << "SPRD Power HAL AIDL Service starting with config: " << config_path;

    std::shared_ptr<HintManager> hm = HintManager::GetFromJSON(config_path, false);
    if (!hm) {
        LOG(FATAL) << "Invalid config: " << config_path;
    }

    ABinderProcess_setThreadPoolMaxThreadCount(0);

    std::shared_ptr<Power> pw = ndk::SharedRefBase::make<Power>(hm);

    const std::string instance = std::string(Power::descriptor) + "/default";
    binder_status_t status = AServiceManager_addService(pw->asBinder().get(), instance.c_str());
    CHECK(status == STATUS_OK);
    LOG(INFO) << "SPRD Power HAL AIDL Service started.";

    std::thread initThread([hm]() {
        ::android::base::WaitForProperty(kPowerHalInitProp.data(), "1");
        hm->Start();
        LOG(INFO) << "SPRD Power HAL HintManager started.";
    });
    initThread.detach();

    ABinderProcess_joinThreadPool();

    LOG(ERROR) << "SPRD Power HAL AIDL Service exited unexpectedly.";
    return EXIT_FAILURE;
}
