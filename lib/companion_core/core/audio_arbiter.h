#pragma once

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
class AudioArbiter {
public:
    AudioArbiter() = default;

    // 申请出口。允许则返回 true 并记下被抢占者。
    // 同级申请 = 顶掉自己（换一首歌），也返回 true。
    bool acquire(AudioOwner who) {
        if (who == AudioOwner::NONE) {
            return false;
        }

        if (m_current == AudioOwner::NONE) {
            m_current = who;
            return true;
        }

        if (m_current == who) {
            return true;
        }

        // 高优先级可抢占低优先级
        if (static_cast<uint8_t>(who) > static_cast<uint8_t>(m_current)) {
            // 只有 VOICE_TTS 抢占时才挂起当前所有者
            if (who == AudioOwner::VOICE_TTS) {
                m_suspended = m_current;
            }
            m_current = who;
            return true;
        }

        return false;
    }

    // 主动释放。若自己是抢占者，返回被挂起的一方（调用者据此恢复），否则 NONE。
    AudioOwner release(AudioOwner who) {
        if (who == AudioOwner::NONE || m_current != who) {
            return AudioOwner::NONE;
        }

        m_current = AudioOwner::NONE;
        AudioOwner res = m_suspended;
        m_suspended = AudioOwner::NONE;

        return res;
    }

    AudioOwner current() const { return m_current; }
    AudioOwner suspended() const { return m_suspended; }
    bool holds(AudioOwner who) const { return m_current == who; }

private:
    AudioOwner m_current{AudioOwner::NONE};
    AudioOwner m_suspended{AudioOwner::NONE};
};

} // namespace core
