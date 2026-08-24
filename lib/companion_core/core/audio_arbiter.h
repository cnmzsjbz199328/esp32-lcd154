#pragma once

#include <atomic>
#include <cstdint>

namespace core {

enum class AudioOwner : uint8_t {
    NONE = 0,
    SD_TEST,     // 串口 CLI 的 mp3_play，最低优先级
    MUSIC,
    RADIO,
    VOICE_TTS    // 最高：助手要说话时，音乐/电台必须让位
};

// 单一音频出口的所有权仲裁器
// 纯状态机：不碰 I2S、不碰解码器，只回答"能不能抢""抢完之后谁该恢复"。
//
// acquire()/release() must still only be called while holding
// bsp_audio_owner_mutex() (unchanged from before) -- m_current/m_suspended
// being atomic does not make these two mutating operations lock-free, it
// only makes it safe for holds() to be read from a decode task's hot
// per-frame loop *without* taking that mutex (Phase 7,
// AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md).
class AudioArbiter {
public:
    AudioArbiter() = default;

    // 申请出口。允许则返回 true 并记下被抢占者。
    // 同级申请 = 顶掉自己（换一首歌），也返回 true。
    bool acquire(AudioOwner who) {
        if (who == AudioOwner::NONE) {
            return false;
        }

        const AudioOwner cur = m_current.load(std::memory_order_relaxed);

        if (cur == AudioOwner::NONE) {
            m_current.store(who, std::memory_order_release);
            return true;
        }

        if (cur == who) {
            return true;
        }

        // 高优先级可抢占低优先级
        if (static_cast<uint8_t>(who) > static_cast<uint8_t>(cur)) {
            // 只有 VOICE_TTS 抢占时才挂起当前所有者
            if (who == AudioOwner::VOICE_TTS) {
                m_suspended.store(cur, std::memory_order_relaxed);
            }
            m_current.store(who, std::memory_order_release);
            return true;
        }

        return false;
    }

    // 主动释放。若自己是抢占者，返回被挂起的一方（调用者据此恢复），否则 NONE。
    AudioOwner release(AudioOwner who) {
        if (who == AudioOwner::NONE || m_current.load(std::memory_order_relaxed) != who) {
            return AudioOwner::NONE;
        }

        m_current.store(AudioOwner::NONE, std::memory_order_release);
        const AudioOwner res = m_suspended.load(std::memory_order_relaxed);
        m_suspended.store(AudioOwner::NONE, std::memory_order_relaxed);

        return res;
    }

    AudioOwner current() const { return m_current.load(std::memory_order_acquire); }
    AudioOwner suspended() const { return m_suspended.load(std::memory_order_acquire); }
    bool holds(AudioOwner who) const { return m_current.load(std::memory_order_acquire) == who; }

private:
    std::atomic<AudioOwner> m_current{AudioOwner::NONE};
    std::atomic<AudioOwner> m_suspended{AudioOwner::NONE};
};

} // namespace core
