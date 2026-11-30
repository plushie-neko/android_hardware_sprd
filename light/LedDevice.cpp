/*
 * Copyright (C) 2021-2024 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "LedDevice.h"

#define LOG_TAG "LedDevice"

#include <algorithm>
#include <android-base/logging.h>
#include <chrono>
#include <fstream>
#include <thread>
#include "Utils.h"

namespace aidl {
namespace android {
namespace hardware {
namespace light {

static const uint32_t kDefaultMaxBrightness = 255;
static const std::string kBaseLedsPath = "/sys/class/leds/";
static const std::string kBrightnessNode = "brightness";
static const std::string kMaxBrightnessNode = "max_brightness";
static const std::string kTriggerNode = "trigger";
static const std::string kHwPatternNode = "hw_pattern";
static const std::string kBreathNodes[] = {"breath", "blink"};
static const std::string kBlinkNode = "blink";
static const std::string kStartIdxNode = "start_idx";
static const std::string kDutyPctsNode = "duty_pcts";
static const std::string kPauseLoNode = "pause_lo";
static const std::string kPauseHiNode = "pause_hi";
static const std::string kRampStepMsNode = "ramp_step_ms";

static constexpr int kRampSteps = 8;
static constexpr int kRampMaxStepDurationMs = 50;
static constexpr uint32_t kPatternStepMinMs = 125;
static constexpr uint32_t kPatternBreathRiseMs = 500;
static constexpr uint32_t kPatternBreathHighMs = 500;
static constexpr uint32_t kPatternBreathFallMs = 500;
static constexpr uint32_t kPatternBreathLowMs = 1000;

LedDevice::LedDevice(std::string name)
    : mName(std::move(name)), mIdx(0), mBasePath(kBaseLedsPath + mName + "/") {
    if (!readFromFile(mBasePath + kMaxBrightnessNode, mMaxBrightness) || mMaxBrightness == 0) {
        mMaxBrightness = kDefaultMaxBrightness;
    }

    for (const auto& node : kBreathNodes) {
        if (std::ifstream(mBasePath + node).good()) {
            mBreathNode = node;
            break;
        }
    }

    mSupportsTimed = std::ifstream(mBasePath + kBlinkNode).good() &&
                     std::ifstream(mBasePath + kStartIdxNode).good() &&
                     std::ifstream(mBasePath + kDutyPctsNode).good() &&
                     std::ifstream(mBasePath + kPauseLoNode).good() &&
                     std::ifstream(mBasePath + kPauseHiNode).good() &&
                     std::ifstream(mBasePath + kRampStepMsNode).good();

    std::ifstream triggerStream(mBasePath + kTriggerNode);
    std::string triggers;
    if (triggerStream && std::getline(triggerStream, triggers) &&
        triggers.find("pattern") != std::string::npos) {
        mSupportsPattern = true;
    }
}

std::string LedDevice::getName() const {
    return mName;
}

bool LedDevice::supportsBreath() const {
    return !mBreathNode.empty() || mSupportsPattern;
}

bool LedDevice::supportsTimed() const {
    return mSupportsTimed || mSupportsPattern;
}

bool LedDevice::exists() const {
    return std::ifstream(mBasePath + kBrightnessNode).good();
}

static std::string getScaledDutyPercent(uint8_t brightness) {
    std::string output;
    for (int i = 0; i < kRampSteps; i++) {
        if (i != 0) output += ",";
        output += std::to_string(i * 100 * brightness / (0xFF * kRampSteps));
    }
    return output;
}

bool LedDevice::setBrightness(uint8_t value, LightMode mode, uint32_t flashOnMs,
                              uint32_t flashOffMs) {
    if (mSupportsTimed) writeToFile(mBasePath + kBlinkNode, 0);
    if (!mBreathNode.empty()) writeToFile(mBasePath + mBreathNode, 0);

    if (mSupportsPattern) {
        uint32_t scaled = scaleBrightness(value, mMaxBrightness);
        // Clearing trigger resets SC27xx BLTC LED_RUN/LED_TYPE cleanly.
        writeToFile(mBasePath + kTriggerNode, "none");
        if (scaled == 0 || mode == LightMode::STATIC) {
            return writeToFile(mBasePath + kBrightnessNode, scaled);
        }

        uint32_t riseMs = (mode == LightMode::BREATH) ? kPatternBreathRiseMs : kPatternStepMinMs;
        uint32_t highMs = (mode == LightMode::BREATH)
                                  ? kPatternBreathHighMs
                                  : std::max(kPatternStepMinMs, flashOnMs);
        uint32_t fallMs = (mode == LightMode::BREATH) ? kPatternBreathFallMs : kPatternStepMinMs;
        uint32_t lowMs = (mode == LightMode::BREATH)
                                 ? kPatternBreathLowMs
                                 : std::max(kPatternStepMinMs, flashOffMs);

        if (writeToFile(mBasePath + kTriggerNode, "pattern")) {
            std::string pattern = "0 " + std::to_string(riseMs) + " " + std::to_string(scaled) +
                                  " " + std::to_string(highMs) + " 0 " + std::to_string(fallMs) +
                                  " 0 " + std::to_string(lowMs);
            // ueventd applies 0660 system:system to hw_pattern asynchronously on trigger switch.
            for (int attempt = 0; attempt < 10; ++attempt) {
                if (writeToFile(mBasePath + kHwPatternNode, pattern)) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            writeToFile(mBasePath + kTriggerNode, "none");
        }
        return writeToFile(mBasePath + kBrightnessNode, scaled);
    }

    switch (mode) {
        case LightMode::TIMED:
            if (mSupportsTimed) {
                int32_t stepDuration = kRampMaxStepDurationMs;
                int32_t pauseLo = flashOffMs;
                int32_t pauseHi = static_cast<int32_t>(flashOnMs) - (stepDuration * kRampSteps * 2);
                if (pauseHi < 0) {
                    stepDuration = flashOnMs / (kRampSteps * 2);
                    pauseHi = 0;
                }
                return writeToFile(mBasePath + kStartIdxNode, mIdx * kRampSteps) &&
                       writeToFile(mBasePath + kDutyPctsNode, getScaledDutyPercent(value)) &&
                       writeToFile(mBasePath + kPauseLoNode, pauseLo) &&
                       writeToFile(mBasePath + kPauseHiNode, pauseHi) &&
                       writeToFile(mBasePath + kRampStepMsNode, stepDuration) &&
                       writeToFile(mBasePath + kBlinkNode, 1);
            }
            [[fallthrough]];
        case LightMode::BREATH:
            if (!mBreathNode.empty()) {
                return writeToFile(mBasePath + mBreathNode, value > 0 ? 1 : 0);
            }
            [[fallthrough]];
        case LightMode::STATIC:
            return writeToFile(mBasePath + kBrightnessNode, scaleBrightness(value, mMaxBrightness));
        default:
            LOG(ERROR) << "Unknown mode: " << mode;
            return false;
    }
}

void LedDevice::setIdx(int idx) {
    mIdx = idx;
}

void LedDevice::dump(int fd) const {
    dprintf(fd,
            "Name: %s, index: %d, exists: %d, base path: %s, max brightness: %u, "
            "supports breath: %d, supports timed: %d, supports pattern: %d",
            mName.c_str(), mIdx, exists(), mBasePath.c_str(), mMaxBrightness, supportsBreath(),
            supportsTimed(), mSupportsPattern);
}

}  // namespace light
}  // namespace hardware
}  // namespace android
}  // namespace aidl
