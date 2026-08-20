#ifndef APPS_MUSIC_H
#define APPS_MUSIC_H

#include "apps/iapp.h"
#include "core/led_cue.h"
#include "core/types.h"
#include "core/music_track.h"
#include "render/gfx_canvas.h"

namespace apps {

/**
 * @brief Sub-application for the voice-controlled Cyber Music Player.
 *
 * Implements IApp lifecycle with 0 dynamic heap allocations in onUpdate/onRender.
 *
 * The app owns the state machine and nothing else. Search results and playback
 * position are pushed in by the platform layer (see the setters below), the same
 * way RadioApp is driven by the network task â€” so the app stays hardware- and
 * network-free, and never shows a track it did not actually receive.
 */
class MusicApp : public IApp {
public:
    static constexpr size_t MAX_SEARCH_RESULTS = core::MUSIC_MAX_RESULTS;

    MusicApp();
    ~MusicApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    const core::LedRing* ledRing() const override { return &m_ring; }

    // --- Driven by user intent ---

    // Open the voice window. Clears the previous error, so a retry does not
    // inherit the last failure.
    void startActiveListening(float seconds = core::MUSIC_LISTEN_WINDOW_S);

    // --- Driven by the platform layer ---

    // A query has gone upstream; the card shows it while we wait.
    void beginSearch(const char* query);

    // Local text being composed before submission. This does not start a
    // request or change the state machine.
    void setQueryDraft(const char* query);

    // Search came back with something playable.
    void setSearchResults(const core::MusicTrackItem* items, size_t count,
                          float selectionWindowSec = core::MUSIC_LISTEN_WINDOW_S);

    // Search came back empty, or could not be made at all. Returns to the voice
    // window so the user can simply say something else.
    void setSearchFailed(core::MusicError why);

    // Commit a choice. Enters PLAYING optimistically; onPlaybackError() takes it
    // back out if the stream never arrives.
    void selectTrack(size_t index);

    // Real playback position, from the decoder. Nothing else moves the progress
    // bar: a bar that advances without audio is a lie the user cannot detect.
    void onPlaybackProgress(uint16_t currentSec, uint16_t durationSec);
    void onPlaybackEnded();
    void onPlaybackError(core::MusicError why = core::MusicError::STREAM_FAILED);

    void setSongInfo(const char* title, const char* artist, const char* album,
                     uint16_t durationSec);

    // --- Queries ---

    core::MusicState getState() const { return m_state; }
    core::MusicError getError() const { return m_error; }
    float  getListeningTimeRemaining() const { return m_listeningTimer; }
    size_t getResultCount() const { return m_resultCount; }
    size_t getSelectedIndex() const { return m_selectedIndex; }
    float  getPlaybackProgress() const { return m_playbackProgress; }
    const char* getCurrentTitle() const { return m_currentTitle; }
    const char* getCurrentArtist() const { return m_currentArtist; }
    const char* getQuery() const { return m_query; }
    const core::MusicTrackItem& getResult(size_t i) const { return m_results[i]; }

    // True once a track has been committed, i.e. the play/pause control has
    // something to act on.
    bool hasTrack() const { return m_hasTrack; }

private:
    void renderHeader(render::GfxCanvas& canvas);
    void renderListeningState(render::GfxCanvas& canvas);
    void renderSearchingState(render::GfxCanvas& canvas);
    void renderTrackSelectionState(render::GfxCanvas& canvas);
    void renderPlayerState(render::GfxCanvas& canvas);
    void renderKeyHint(render::GfxCanvas& canvas);

    void contextAction();
    void stepSelection(int delta);
    void updateRing(float deltaTime);

    core::LedRing m_ring;
    core::MusicState m_state{core::MusicState::IDLE_LISTENING};
    core::MusicError m_error{core::MusicError::NONE};
    float m_listeningTimer{core::MUSIC_LISTEN_WINDOW_S};
    float m_animTime{0.0f};
    float m_playbackProgress{0.0f}; // 0.0 to 1.0, from the real playback position

    core::MusicTrackItem m_results[MAX_SEARCH_RESULTS]{};
    size_t m_resultCount{0};
    size_t m_selectedIndex{0};

    // All empty until a search returns. There is no demo track: an empty card is
    // honest, a plausible one is not.
    char m_query[32]{""};
    char m_currentTitle[32]{""};
    char m_currentArtist[32]{""};
    char m_currentAlbum[32]{""};
    uint16_t m_durationSec{0};
    uint16_t m_currentSec{0};
    bool m_hasTrack{false};
};

} // namespace apps

#endif // APPS_MUSIC_H
