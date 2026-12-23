// Smooth mode's decisions, kept apart from Windows and the GPU so they can be
// tested anywhere: spotting repeated frames, and choosing what to show for
// each frame the capture card delivers.
//
// A Switch game running at 30 fps still sends 60 frames a second over HDMI:
// each real frame arrives twice (new, repeat, new, repeat...). Smooth mode
// shows a made-up in-between frame when a new real frame arrives, then shows
// the real frame one capture later, in the slot its repeat would have used.
// So real frames reach the screen one capture (about 16.7 ms) later than
// with Smooth mode off, plus the time to draw the in-between frame.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lumo {

// Brightness of every 4th pixel in each direction: enough to tell a repeat
// from a new frame, and small enough to compare in well under a millisecond.
struct LumaGrid {
    std::vector<uint8_t> values;
    uint32_t width = 0;   // samples across
    uint32_t height = 0;  // samples down
};

constexpr uint32_t kLumaGridStep = 4;

// Samples an 8-bit brightness plane. bytesPerPixel is 1 for NV12's Y plane
// and 2 for YUY2 (brightness is every other byte). A negative pitch walks
// the rows upwards.
void SampleLumaGrid(const uint8_t* plane, std::ptrdiff_t pitch, uint32_t width, uint32_t height,
                    uint32_t bytesPerPixel, LumaGrid& out);

struct LumaDiff {
    bool valid = false;           // false when the grids differ in size or are empty
    double mean = 0.0;            // average difference, in 8-bit levels
    double changedFraction = 0.0; // share of samples that changed by more than 6 levels
    int maxDiff = 0;              // largest single difference
};

LumaDiff CompareLuma(const LumaGrid& a, const LumaGrid& b);

// A repeat is a near copy. HDMI sends the same picture again, but a capture
// card adds a little noise of its own, so a few samples may move by a level
// or two. A slow pan still changes many samples and counts as new.
bool IsRepeat(const LumaDiff& d);

// So different that there is no motion to follow (a cut, a menu opening):
// better to show the new frame straight away than a muddled mix.
bool IsSceneCut(const LumaDiff& d);

// Many Switch games draw at less than 1080p and the console stretches the
// picture before sending it. A stretch by 1.5 (720p to 1080p) repeats every
// 3 pixels: the blur differs between the 3 positions in each group, which
// shows up as uneven sharpness by x mod 3 (and y mod 3). Other sizes repeat
// every 4 (810p), 5 (864p) or 6 (900p) pixels.
struct StretchInfo {
    int period = 0;   // pixels per repeat, or 0 if no stretch was found
    int offsetX = 0;  // which column of each group is the blurriest, minus 1
    int offsetY = 0;  // the same for rows (0 for a centred 1.5x stretch)
    double strength = 0.0;  // how uneven, for the log
};

// Measures one 8-bit brightness plane (bytesPerPixel as in SampleLumaGrid).
// Reads every 16th row and column, so it takes well under a millisecond.
StretchInfo DetectStretch(const uint8_t* plane, std::ptrdiff_t pitch, uint32_t width,
                          uint32_t height, uint32_t bytesPerPixel);

// Settles on a stretch only after it is seen in most recent frames, so a dark
// or still scene doesn't make it flip.
class StretchTracker {
public:
    // Returns true when the settled answer changed.
    bool Add(const StretchInfo& info);
    const StretchInfo& Current() const { return current_; }
    void Reset() { *this = StretchTracker{}; }
    static constexpr int kWindow = 8;

private:
    StretchInfo recent_[kWindow];
    int count_ = 0;
    int next_ = 0;
    StretchInfo current_;
};

enum class SmoothAction {
    ShowCapture,    // show the frame just captured
    ShowInBetween,  // show the made-up frame now; the real one waits one capture
};

class SmoothPacer {
public:
    // Call once for each captured frame. isNew: it differs from the last new
    // frame. sceneCut: see IsSceneCut. arrivalMs: when it arrived, in
    // milliseconds on any steady clock.
    SmoothAction OnCapture(bool isNew, bool sceneCut, double arrivalMs);

    // A real frame waits for its slot after an in-between frame.
    bool Holding() const { return holding_; }
    // When the waiting real frame arrived.
    double HeldSinceMs() const { return heldSinceMs_; }
    // Shows the waiting frame now (used when the next capture is late).
    void Release() { holding_ = false; }

    // The last captures followed the 30 fps pattern (new, repeat, new...).
    bool Steady30() const;
    // Smooth mode is following the 30 fps pattern. It starts once the
    // pattern is steady and stops only after 2 breaks within 8 captures,
    // so one odd capture (a dropped frame, a near still scene) doesn't
    // switch it off and on.
    bool Locked() const { return locked_; }

    void Reset();

    // How many in-between captures must agree before Smooth mode starts.
    static constexpr int kPatternLength = 6;
    // Breaks within the last kBreakWindow captures that stop the lock.
    static constexpr int kBreaksToUnlock = 2;
    static constexpr int kBreakWindow = 8;

private:
    uint32_t history_ = 0;  // bit 0 is the newest capture; 1 = new frame
    int count_ = 0;         // captures in history_, up to 32
    uint32_t breaks_ = 0;   // bit 0 is the newest capture; 1 = it broke the pattern
    bool locked_ = false;
    bool holding_ = false;
    double heldSinceMs_ = 0.0;
    double lastNewMs_ = -1.0;
};

// Even timing, an option beside SmoothPacer for games that don't hold a
// steady 30 fps. SmoothPacer wants new, repeat, new, repeat... and pauses
// when a picture stays for a third capture or an icon moves between two
// pictures. EvenPacer goes by when each picture arrived instead: any picture
// that comes 2 or 3 captures after the last one gets an in-between frame.
//
// The in-between frame is still the halfway one, and the real frame still
// waits exactly one capture, so it adds no more delay than SmoothPacer. After
// 3 captures, halfway turns one long jump into two equal steps.
class EvenPacer {
public:
    // Call once for each captured frame, before OnCapture. diff compares it
    // with the last new frame. False for a repeat, and for a capture where
    // only a small part moved compared with the game's recent pictures (an
    // animated icon over a 30 fps world): it still reaches the screen, but
    // it isn't the game's next picture.
    bool IsNew(const LumaDiff& diff);
    // Whether the frame last given to IsNew is a scene cut. A fast camera turn
    // can change as much of the picture as a cut does, but so did the pictures
    // just before it. A cut stands out from them.
    bool IsCut() const { return cut_; }

    // As in SmoothPacer.
    SmoothAction OnCapture(bool isNew, bool sceneCut, double arrivalMs);
    bool Holding() const { return holding_; }
    double HeldSinceMs() const { return heldSinceMs_; }
    void Release() { holding_ = false; }
    // The game's pictures are arriving at a pace that can be smoothed.
    bool Locked() const { return locked_; }
    void Reset() { *this = EvenPacer{}; }

    // Good gaps in a row before it starts, with no two new pictures back to
    // back within kFastWindow.
    static constexpr int kGapsToLock = 3;
    // Times two new pictures came back to back, within the last
    // kFastWindow captures, that stop it: the game runs faster than 30.
    static constexpr int kFastToUnlock = 2;
    static constexpr int kFastWindow = 8;

private:
    static constexpr int kRecent = 7;
    double recentChange_[kRecent] = {};  // how much of the picture each new capture changed
    int nextRecent_ = 0;
    static constexpr int kRecentNew = 3;
    double recentMean_[kRecentNew] = {};  // average change of the last new pictures, in levels
    int nextMean_ = 0;
    bool cut_ = false;
    uint32_t history_ = 0;  // bit 0 is the newest capture; 1 = new picture
    int goodGaps_ = 0;      // in a row, up to kGapsToLock
    bool locked_ = false;
    bool holding_ = false;
    double heldSinceMs_ = 0.0;
    double lastNewMs_ = -1.0;
    double lastCaptureMs_ = -1.0;
    double captureGapMs_ = 0.0;  // running average time between captures
};

}  // namespace lumo
