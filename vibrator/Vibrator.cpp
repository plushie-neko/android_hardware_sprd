/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "android.hardware.vibrator-service.sprd"

#include "Vibrator.h"

#include <android-base/logging.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

namespace {

constexpr char kInputDir[] = "/dev/input";
constexpr char kPreferredDeviceName[] = "sc27xx:vibrator";
constexpr int32_t kMaxDurationMs = 60000;

bool testBit(unsigned long bit, const unsigned long* array) {
    return (array[bit / (sizeof(unsigned long) * 8)] &
            (1UL << (bit % (sizeof(unsigned long) * 8)))) != 0;
}

bool supportsRumble(int fd) {
    unsigned long ffBits[(FF_CNT + sizeof(unsigned long) * 8 - 1) / (sizeof(unsigned long) * 8)] =
            {};
    if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ffBits)), ffBits) < 0) {
        return false;
    }
    return testBit(FF_RUMBLE, ffBits);
}

int32_t effectDurationMs(Effect effect) {
    switch (effect) {
        case Effect::TICK:
            return 15;
        case Effect::POP:
            return 20;
        case Effect::CLICK:
            return 25;
        case Effect::DOUBLE_CLICK:
            return 35;
        case Effect::THUD:
            return 35;
        case Effect::HEAVY_CLICK:
            return 45;
        default:
            return -1;
    }
}

uint16_t strengthMagnitude(EffectStrength strength) {
    switch (strength) {
        case EffectStrength::LIGHT:
            return 0x5555;
        case EffectStrength::MEDIUM:
            return 0xAAAA;
        case EffectStrength::STRONG:
            return 0xFFFF;
        default:
            return 0;
    }
}

}  // namespace

Vibrator::Vibrator() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        openInputDeviceLocked();
    }
    mWorker = std::thread(&Vibrator::callbackLoop, this);
}

Vibrator::~Vibrator() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mShutdown = true;
        mHasPending = false;
        mPendingCallback.reset();
        stopEffectLocked();
        if (mFd >= 0) {
            close(mFd);
            mFd = -1;
        }
    }
    mCond.notify_all();
    if (mWorker.joinable()) {
        mWorker.join();
    }
}

int Vibrator::openInputDeviceLocked() {
    if (mFd >= 0) {
        return mFd;
    }

    DIR* dir = opendir(kInputDir);
    if (!dir) {
        PLOG(ERROR) << "Failed to open " << kInputDir;
        return -1;
    }

    int fallbackFd = -1;
    std::string fallbackPath;

    while (struct dirent* entry = readdir(dir)) {
        if (strncmp(entry->d_name, "event", 5) != 0) {
            continue;
        }

        std::string path = std::string(kInputDir) + "/" + entry->d_name;
        int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }

        char name[128] = {};
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && supportsRumble(fd)) {
            if (strcmp(name, kPreferredDeviceName) == 0) {
                LOG(INFO) << "Opened vibrator input device " << path << " (" << name << ")";
                if (fallbackFd >= 0) {
                    close(fallbackFd);
                }
                closedir(dir);
                mFd = fd;
                return mFd;
            }
            if (fallbackFd < 0 && strstr(name, "vibra") != nullptr) {
                fallbackFd = fd;
                fallbackPath = path;
                continue;
            }
        }
        close(fd);
    }

    closedir(dir);

    if (fallbackFd >= 0) {
        LOG(INFO) << "Opened fallback vibrator input device " << fallbackPath;
        mFd = fallbackFd;
        return mFd;
    }

    LOG(ERROR) << "No FF_RUMBLE vibrator input device found in " << kInputDir;
    return -1;
}

bool Vibrator::startEffectLocked(int32_t timeoutMs, uint16_t magnitude) {
    if (openInputDeviceLocked() < 0) {
        return false;
    }

    stopEffectLocked();

    const int32_t clampedMs = std::clamp(timeoutMs, 1, kMaxDurationMs);

    struct ff_effect effect = {};
    effect.type = FF_RUMBLE;
    effect.id = -1;
    effect.u.rumble.strong_magnitude = magnitude;
    effect.u.rumble.weak_magnitude = 0;
    effect.replay.length = static_cast<uint16_t>(clampedMs);
    effect.replay.delay = 0;

    if (ioctl(mFd, EVIOCSFF, &effect) < 0) {
        PLOG(ERROR) << "EVIOCSFF failed";
        return false;
    }
    mEffectId = effect.id;

    struct input_event play = {};
    play.type = EV_FF;
    play.code = static_cast<uint16_t>(mEffectId);
    play.value = 1;

    if (write(mFd, &play, sizeof(play)) != sizeof(play)) {
        PLOG(ERROR) << "Failed to start FF_RUMBLE playback";
        ioctl(mFd, EVIOCRMFF, mEffectId);
        mEffectId = -1;
        return false;
    }

    return true;
}

void Vibrator::stopEffectLocked() {
    if (mFd < 0 || mEffectId < 0) {
        return;
    }

    struct input_event stop = {};
    stop.type = EV_FF;
    stop.code = static_cast<uint16_t>(mEffectId);
    stop.value = 0;
    (void)write(mFd, &stop, sizeof(stop));

    if (ioctl(mFd, EVIOCRMFF, mEffectId) < 0) {
        PLOG(WARNING) << "EVIOCRMFF failed for effect " << mEffectId;
    }
    mEffectId = -1;
}

void Vibrator::callbackLoop() {
    std::unique_lock<std::mutex> lock(mMutex);
    while (!mShutdown) {
        if (!mHasPending) {
            mCond.wait(lock, [this] { return mShutdown || mHasPending; });
            continue;
        }

        const uint64_t gen = mGeneration;
        const auto deadline = mDeadline;
        mCond.wait_until(lock, deadline,
                         [this, gen] { return mShutdown || mGeneration != gen; });

        if (mShutdown) {
            break;
        }
        if (mGeneration != gen || !mHasPending) {
            continue;
        }

        auto cb = std::move(mPendingCallback);
        mHasPending = false;
        lock.unlock();

        if (cb != nullptr) {
            if (!cb->onComplete().isOk()) {
                LOG(WARNING) << "Failed to notify IVibratorCallback::onComplete";
            }
        }

        lock.lock();
    }
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
                    IVibrator::CAP_AMPLITUDE_CONTROL;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mGeneration++;
        mHasPending = false;
        mPendingCallback.reset();
        stopEffectLocked();
    }
    mCond.notify_one();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    {
        std::lock_guard<std::mutex> lock(mMutex);
        const uint16_t magnitude = static_cast<uint16_t>(std::lround(mAmplitude * 0xFFFF));
        if (!startEffectLocked(timeoutMs, magnitude)) {
            return ndk::ScopedAStatus::fromServiceSpecificError(EIO);
        }

        mGeneration++;
        if (callback != nullptr) {
            mHasPending = true;
            mPendingCallback = callback;
            mDeadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(std::clamp(timeoutMs, 1, kMaxDurationMs));
        } else {
            mHasPending = false;
            mPendingCallback.reset();
        }
    }
    mCond.notify_one();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    const int32_t durationMs = effectDurationMs(effect);
    const uint16_t magnitude = strengthMagnitude(strength);
    if (durationMs < 0 || magnitude == 0) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!startEffectLocked(durationMs, magnitude)) {
            return ndk::ScopedAStatus::fromServiceSpecificError(EIO);
        }

        mGeneration++;
        if (callback != nullptr) {
            mHasPending = true;
            mPendingCallback = callback;
            mDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(durationMs);
        } else {
            mHasPending = false;
            mPendingCallback.reset();
        }
    }
    mCond.notify_one();

    *_aidl_return = durationMs;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {
            Effect::CLICK,
            Effect::DOUBLE_CLICK,
            Effect::TICK,
            Effect::THUD,
            Effect::POP,
            Effect::HEAVY_CLICK,
    };
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (amplitude <= 0.0f || amplitude > 1.0f || std::isnan(amplitude)) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    std::lock_guard<std::mutex> lock(mMutex);
    mAmplitude = amplitude;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool /*enabled*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t* /*maxDelayMs*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t* /*maxSize*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(
        std::vector<CompositePrimitive>* /*supported*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive /*primitive*/,
                                                  int32_t* /*durationMs*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>& /*composite*/,
                                     const std::shared_ptr<IVibratorCallback>& /*callback*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* /*_aidl_return*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t /*id*/, Effect /*effect*/,
                                            EffectStrength /*strength*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t /*id*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
