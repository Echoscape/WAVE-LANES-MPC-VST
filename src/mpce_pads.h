// mpce_pads.h - the four corners of an MPCe pad, for any instrument built with the MPC Plugin SDK 1.2 or later.
//
// The MPC has no "corner" message. With MPE on it gives each note its own channel and sends pitch bend and CC 74 on
// that channel just before the note-on and while the pad is held (docs/mpe.md in the SDK). This class reads them as the
// left-right and up-down position of the finger and turns them into four corner strengths, 0..1.
//
//   pads.set(on, follow);                    once per block
//   pads.move(ch, mpeIn.bend(ch), slide);    after every bend or CC 74 (slide 0..1)
//   pads.noteOn(ch); pads.noteOff(ch);
//   pads.advance(n / sampleRate);            once per control step
//   pads.weight(ch, corner)                  strength of a corner for the note on that channel
//
// A pad or keyboard without position stays in the middle, where every corner is 0: the sound is untouched.
#pragma once
#include <algorithm>
#include <cmath>

class MpcePads
{
public:
    enum Corner { TopLeft, TopRight, LowLeft, LowRight, kCorners, kNone = -1 };
    static constexpr float kDead = 0.08f;        // closer to the middle than this is no corner

    void reset() { for (Pad& p : p_) p = Pad(); last_ = 0; reach_ = kFirstReach; }
    void set(bool on, bool follow)
    {
        if (on_ && !on) reset();
        if (follow != follow_) for (Pad& p : p_) p.latched = kNone;
        on_ = on; follow_ = follow;
    }
    bool on() const { return on_; }

    void move(int ch, float bend, float slide)
    {
        if (!on_) return;
        Pad& p = p_[ch & 15]; const float b = std::fabs(bend);
        // How far a pad bends depends on the track's bend range, so the widest bend seen so far counts as the edge.
        reach_ = std::max(reach_, b);
        p.bend = bend; p.y = std::max(-1.0f, std::min(1.0f, slide * 2 - 1 - kSlideCentre));
        if (p.held) latch(p);
    }
    void noteOn(int ch)
    {
        if (!on_) return;
        Pad& p = p_[ch & 15]; p.held = true; p.latched = kNone; last_ = ch & 15; latch(p);
        for (int c = 0; c < kCorners; ++c) p.w[c] = target(p, c);      // the note starts in its corner, no fade
    }
    void noteOff(int ch) { p_[ch & 15].held = false; }                 // a release keeps its corner

    void advance(float seconds)
    {
        if (!on_) return;
        const float k = 1.0f - std::exp(-seconds / 0.012f);
        for (Pad& p : p_) for (int c = 0; c < kCorners; ++c) p.w[c] += k * (target(p, c) - p.w[c]);
    }
    float weight(int ch, int corner) const { return on_ ? p_[ch & 15].w[corner] : 0.0f; }

    // for the screen: the pad played last
    int   shownCorner() const { const Pad& p = p_[last_]; return !on_ || !p.held ? kNone : follow_ ? cornerOf(p) : p.latched; }
    float shownX() const { return x(p_[last_]); }
    float shownY() const { return p_[last_].y; }
    float shownBend() const { return p_[last_].bend; }
    int   shownChannel() const { return last_; }

private:
    static constexpr float kFirstReach = 0.02f;                        // about one semitone of a 48 semitone range
    static constexpr float kSlideCentre = 2 * 64.0f / 127.0f - 1;
    struct Pad { float bend = 0, y = 0, w[kCorners] = {0, 0, 0, 0}; int latched = kNone; bool held = false; };

    float x(const Pad& p) const { return std::max(-1.0f, std::min(1.0f, p.bend / reach_)); }
    int cornerOf(const Pad& p) const
    {
        const float px = x(p); if (std::max(std::fabs(px), std::fabs(p.y)) < kDead) return kNone;
        return p.y >= 0 ? (px < 0 ? TopLeft : TopRight) : (px < 0 ? LowLeft : LowRight);
    }
    void latch(Pad& p) { if (p.latched == kNone) p.latched = cornerOf(p); }   // the position may arrive just after the note
    float target(const Pad& p, int c) const
    {
        if (!follow_) return p.latched == c ? 1.0f : 0.0f;
        const float px = x(p), r = std::max(std::fabs(px), std::fabs(p.y)); if (r < 1e-4f) return 0;
        const float sx = c == TopRight || c == LowRight ? 1.0f : -1.0f, sy = c == TopLeft || c == TopRight ? 1.0f : -1.0f;
        return r * 0.25f * (1 + sx * px / r) * (1 + sy * p.y / r);
    }
    Pad p_[16]; int last_ = 0; float reach_ = kFirstReach; bool on_ = false, follow_ = false;
};
