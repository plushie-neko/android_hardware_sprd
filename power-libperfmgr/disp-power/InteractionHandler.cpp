/*
 * Copyright (C) 2018 The Android Open Source Project
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "android.hardware.power-service.sprd-libperfmgr"
#define ATRACE_TAG (ATRACE_TAG_POWER | ATRACE_TAG_HAL)

#include "InteractionHandler.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>
#include <utils/Log.h>
#include <utils/Trace.h>

#include <memory>
#include <vector>

#define MAX_LENGTH 64
#define MSINSEC 1000L
#define USINMS 1000000L

static const std::vector<std::string> fb_idle_paths = {
        "/sys/class/drm/card0/device/idle_state",
        "/sys/class/graphics/fb0/idle_state",
};

InteractionHandler::InteractionHandler(std::shared_ptr<HintManager> const &hint_manager)
    : mState(INTERACTION_STATE_UNINITIALIZED),
      mIdleFd(-1),
      mEventFd(-1),
      mWaitMs(100),
      mMinDurationMs(800),
      mMaxDurationMs(4000),
      mDurationMs(0),
      mLastTimespec({0, 0}),
      mHintManager(hint_manager) {}

InteractionHandler::~InteractionHandler() {
    Exit();
}

static int fb_idle_open(void) {
    for (const auto &path : fb_idle_paths) {
        int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            return fd;
        }
    }
    return -1;
}

bool InteractionHandler::Init() {
    std::lock_guard<std::mutex> lk(mLock);

    if (mState != INTERACTION_STATE_UNINITIALIZED) {
        return true;
    }

    mIdleFd = fb_idle_open();
    if (mIdleFd < 0) {
        ALOGI("No display idle_state sysfs node; using timer-based INTERACTION boost");
    }

    mEventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (mEventFd < 0) {
        ALOGE("Unable to create event fd (%d)", errno);
        if (mIdleFd >= 0) {
            close(mIdleFd);
            mIdleFd = -1;
        }
        return false;
    }

    mState = INTERACTION_STATE_IDLE;
    mThread = std::make_unique<std::thread>(&InteractionHandler::Routine, this);
    return true;
}

void InteractionHandler::Exit() {
    std::unique_lock<std::mutex> lk(mLock);
    if (mState == INTERACTION_STATE_UNINITIALIZED) {
        return;
    }

    AbortWaitLocked();
    mState = INTERACTION_STATE_UNINITIALIZED;
    lk.unlock();

    mCond.notify_all();
    if (mThread && mThread->joinable()) {
        mThread->join();
    }

    if (mEventFd >= 0) {
        close(mEventFd);
        mEventFd = -1;
    }
    if (mIdleFd >= 0) {
        close(mIdleFd);
        mIdleFd = -1;
    }
}

void InteractionHandler::PerfLock() {
    ALOGV("%s: acquiring perf lock", __func__);
    if (!mHintManager->DoHint("INTERACTION")) {
        ALOGE("%s: do hint INTERACTION failed", __func__);
    }
    ATRACE_INT("interaction_lock", 1);
}

void InteractionHandler::PerfRel() {
    ALOGV("%s: releasing perf lock", __func__);
    if (!mHintManager->EndHint("INTERACTION")) {
        ALOGE("%s: end hint INTERACTION failed", __func__);
    }
    ATRACE_INT("interaction_lock", 0);
}

size_t InteractionHandler::CalcTimespecDiffMs(struct timespec start, struct timespec end) {
    size_t diff_in_ms = 0;
    diff_in_ms += (end.tv_sec - start.tv_sec) * MSINSEC;
    diff_in_ms += (end.tv_nsec - start.tv_nsec) / USINMS;
    return diff_in_ms;
}

void InteractionHandler::Acquire(int32_t duration) {
    ATRACE_CALL();

    std::lock_guard<std::mutex> lk(mLock);
    if (mState == INTERACTION_STATE_UNINITIALIZED) {
        ALOGW("%s: called while uninitialized", __func__);
        return;
    }

    int32_t inputDuration = duration + 400;
    int32_t finalDuration;
    if (inputDuration > mMaxDurationMs) {
        finalDuration = mMaxDurationMs;
    } else if (inputDuration > mMinDurationMs) {
        finalDuration = inputDuration;
    } else {
        finalDuration = mMinDurationMs;
    }

    struct timespec cur_timespec;
    clock_gettime(CLOCK_MONOTONIC, &cur_timespec);
    if (mState != INTERACTION_STATE_IDLE && finalDuration <= mDurationMs) {
        size_t elapsed_time = CalcTimespecDiffMs(mLastTimespec, cur_timespec);
        if (elapsed_time <= static_cast<size_t>(mDurationMs - finalDuration)) {
            ALOGV("%s: Previous duration (%d) covers this (%d) elapsed: %zu", __func__, mDurationMs,
                  finalDuration, elapsed_time);
            return;
        }
    }
    mLastTimespec = cur_timespec;
    mDurationMs = finalDuration;

    ALOGV("%s: input: %d final duration: %d", __func__, duration, finalDuration);

    if (mState == INTERACTION_STATE_WAITING) {
        AbortWaitLocked();
    } else if (mState == INTERACTION_STATE_IDLE) {
        PerfLock();
    }

    mState = INTERACTION_STATE_INTERACTION;
    mCond.notify_one();
}

void InteractionHandler::Release() {
    std::lock_guard<std::mutex> lk(mLock);
    if (mState == INTERACTION_STATE_WAITING) {
        ATRACE_CALL();
        PerfRel();
        mState = INTERACTION_STATE_IDLE;
    } else {
        uint64_t val;
        ssize_t ret = read(mEventFd, &val, sizeof(val));
        ALOGW_IF(ret < 0 && errno != EAGAIN, "%s: failed to clear eventfd (%zd, %d)", __func__, ret,
                 errno);
    }
}

void InteractionHandler::AbortWaitLocked() {
    uint64_t val = 1;
    ssize_t ret = write(mEventFd, &val, sizeof(val));
    if (ret != sizeof(val)) {
        ALOGW("Unable to write to event fd (%zd)", ret);
    }
}

void InteractionHandler::WaitForIdle(int32_t wait_ms, int32_t timeout_ms) {
    char data[MAX_LENGTH];
    ssize_t ret;
    struct pollfd pfd[2];

    ATRACE_CALL();

    ALOGV("%s: wait:%d timeout:%d", __func__, wait_ms, timeout_ms);

    pfd[0].fd = mEventFd;
    pfd[0].events = POLLIN;
    pfd[0].revents = 0;

    if (mIdleFd < 0) {
        ret = poll(pfd, 1, timeout_ms);
        if (ret < 0) {
            ALOGE("%s: error in timer poll (%d)", __func__, errno);
        } else if (ret == 0) {
            ALOGV("%s: timer-based interaction boost expired", __func__);
        } else if (pfd[0].revents) {
            ALOGV("%s: timer-based interaction boost refreshed/aborted", __func__);
        }
        return;
    }

    pfd[1].fd = mIdleFd;
    pfd[1].events = POLLPRI | POLLERR;
    pfd[1].revents = 0;

    ret = poll(pfd, 1, wait_ms);
    if (ret > 0) {
        ALOGV("%s: wait aborted", __func__);
        return;
    } else if (ret < 0) {
        ALOGE("%s: error in poll while waiting", __func__);
        return;
    }

    ret = pread(mIdleFd, data, sizeof(data) - 1, 0);
    if (ret <= 0) {
        ALOGE("%s: Unexpected EOF reading idle_state", __func__);
        return;
    }
    data[ret] = '\0';

    if (!strncmp(data, "idle", 4)) {
        ALOGV("%s: already idle", __func__);
        return;
    }

    ret = poll(pfd, 2, timeout_ms);
    if (ret < 0) {
        ALOGE("%s: Error on waiting for idle (%zd)", __func__, ret);
    } else if (ret == 0) {
        ALOGV("%s: timed out waiting for idle", __func__);
    } else if (pfd[0].revents) {
        ALOGV("%s: wait for idle aborted", __func__);
    } else if (pfd[1].revents) {
        ALOGV("%s: idle detected", __func__);
    }
}

void InteractionHandler::Routine() {
    std::unique_lock<std::mutex> lk(mLock, std::defer_lock);

    while (true) {
        lk.lock();
        mCond.wait(lk, [&] { return mState != INTERACTION_STATE_IDLE; });
        if (mState == INTERACTION_STATE_UNINITIALIZED) {
            return;
        }
        int32_t duration = mDurationMs;
        mState = INTERACTION_STATE_WAITING;
        lk.unlock();

        WaitForIdle(mWaitMs, duration);
        Release();
    }
}
