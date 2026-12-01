#pragma once

#include <stdint.h>

enum class BreathState { Background, Active, After };

struct BreathSettings {
  float triggerRate;
  float rearmRate;
  uint32_t rearmTime;
  uint32_t maxSampleGap;
  uint32_t stopTime;
  uint32_t afterTime;
};

class BreathDetector {
public:
  explicit BreathDetector(const BreathSettings& settings) : settings_(settings) {}

  BreathState state() const { return state_; }

  void update(uint32_t now) {
    if (state_ == BreathState::Active && now - lastBreath_ >= settings_.stopTime) {
      state_ = BreathState::After;
      afterStarted_ = now;
    } else if (state_ == BreathState::After && now - afterStarted_ >= settings_.afterTime) {
      state_ = BreathState::Background;
    }
  }

  bool sample(float humidity, uint32_t now) {
    if (!hasSample_ || now - lastSample_ > settings_.maxSampleGap) {
      previousHumidity_ = humidity;
      lastSample_ = now;
      hasSample_ = true;
      quiet_ = false;
      armed_ = true;
      return false;
    }

    uint32_t elapsed = now - lastSample_;
    if (elapsed == 0) return false;
    float rate = (humidity - previousHumidity_) * 1000.0f / elapsed;
    previousHumidity_ = humidity;
    lastSample_ = now;

    if (!armed_) {
      if (rate <= settings_.rearmRate) {
        if (!quiet_) {
          quiet_ = true;
          quietStarted_ = now;
        } else if (now - quietStarted_ >= settings_.rearmTime) {
          armed_ = true;
        }
      } else {
        quiet_ = false;
      }
    }

    if (armed_ && rate >= settings_.triggerRate) {
      armed_ = false;
      quiet_ = false;
      lastBreath_ = now;
      state_ = BreathState::Active;
      return true;
    }
    return false;
  }

private:
  BreathSettings settings_;
  BreathState state_ = BreathState::Background;
  float previousHumidity_ = 0;
  uint32_t lastSample_ = 0;
  uint32_t lastBreath_ = 0;
  uint32_t afterStarted_ = 0;
  uint32_t quietStarted_ = 0;
  bool hasSample_ = false;
  bool armed_ = true;
  bool quiet_ = false;
};
