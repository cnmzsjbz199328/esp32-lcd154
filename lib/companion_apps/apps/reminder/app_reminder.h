#ifndef APPS_REMINDER_H
#define APPS_REMINDER_H

#include "apps/iapp.h"
#include "core/types.h"
#include "core/reminder.h"
#include "render/gfx_canvas.h"

namespace apps {

class ReminderApp : public IApp {
public:
    ReminderApp() = default;
    ~ReminderApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    core::ReminderManager& getReminderManagerMutable() { return m_reminderMgr; }
    const core::ReminderManager& getReminderManager() const { return m_reminderMgr; }
    void setClock(uint8_t h, uint8_t m, uint8_t s) { m_hour = h; m_minute = m; m_second = s; }
    int checkAlarmTrigger() {
        const int fired = m_reminderMgr.tick(m_hour, m_minute, m_second);
        if (fired >= 0) {
            m_ringingIndex = fired;
            m_ringTimer = 8.0f;
        }
        return fired;
    }

private:
    core::ReminderManager m_reminderMgr;
    uint8_t m_selectedIndex{0};
    uint8_t m_hour{0};
    uint8_t m_minute{0};
    uint8_t m_second{0};
    int m_ringingIndex{-1};
    float m_ringTimer{0.0f};
};

} // namespace apps

#endif // APPS_REMINDER_H
