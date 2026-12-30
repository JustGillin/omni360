// How fast a job in the Queue is going and how long it has left, evened out
// for reading.
//
// Every worker counts its bytes its own way, and none of them steadily: a
// download arrives in bursts, over up to eight connections, and an unpacker
// goes quiet while it writes. Worked out as an average since the start, a
// speed hardly moves; worked out from the last moment, it never holds still.
// So the speed here is what the last few seconds came to, and the time left
// is worked out from a longer stretch, counts down by the clock, and is only
// nudged towards what it works out to be.
//
// A plain struct with no Xbox dependencies, so it can be tried on a PC. All
// zero is a meter that hasn't started, so clearing the job it's in clears it.
// Used under the lock of whichever worker owns the job.
#pragma once

#include <math.h>

struct TransferMeter
{
    int what;                 // what's being measured (the caller's own number); 0 for nothing
    unsigned long long total; // of how much: a change is another file
    unsigned long long moved; // at the last reading
    unsigned long at;         // and when that was
    bool based;               // moved and at are good to measure from
    unsigned long measuredMs;

    // Bytes a second over the last few seconds and over the last half minute.
    // The weights are how much of each average is filled in yet.
    double quick, quickWeight;
    double steady, steadyWeight;

    double leftMs; // as last worked out
    unsigned long leftAt;
    bool leftKnown;

    // What's on screen, held for a moment so it can be read.
    unsigned long long shownSpeed, shownSeconds;
    unsigned long speedAt, secondsAt;
};

#define METER_SAMPLE_MS 100
#define METER_QUICK_MS 5000.0 // a DLC pack is counted 2 MB at a time, which 3 s let through
#define METER_STEADY_MS 30000.0
#define METER_LEFT_MS 10000.0      // how quickly the time left is put right
#define METER_SPEED_AFTER_MS 1000  // a speed is worth showing after this much
#define METER_LEFT_AFTER_MS 3000   // and a time left after this
#define METER_QUIET_MS 1000        // no reading for longer than this counts as standing still
#define METER_SPEED_HOLD_MS 500
#define METER_SECONDS_HOLD_MS 1000

// The next reading is only somewhere to measure from: another file, or a
// download picked up part-way. The speed so far is kept.
inline void MeterRebase(TransferMeter &m)
{
    m.based = false;
    m.leftKnown = false;
}

inline void MeterReset(TransferMeter &m)
{
    const TransferMeter none = {};
    m = none;
}

// moved bytes so far, of total (0 when that isn't known).
inline void MeterNote(TransferMeter &m, unsigned long now, int what, unsigned long long moved, unsigned long long total)
{
    if (what != m.what)
    {
        MeterReset(m);
        m.what = what;
    }
    if (total != m.total || moved < m.moved)
        MeterRebase(m);
    m.total = total;
    if (!m.based)
    {
        m.moved = moved;
        m.at = now;
        m.based = true;
        return;
    }
    // The wait for the first byte is no part of how fast it goes: a RAR's
    // unpacking waits for 32 MB to land, and counting that read as 32 hours
    // left on a game with 40 minutes to go (2026-12-30).
    if (m.measuredMs == 0 && moved == m.moved)
    {
        m.at = now;
        return;
    }
    const unsigned long ms = now - m.at;
    if (ms < METER_SAMPLE_MS)
        return;

    const double rate = (double)(moved - m.moved) * 1000.0 / ms;
    const double quick = 1.0 - exp(-(double)ms / METER_QUICK_MS);
    const double steady = 1.0 - exp(-(double)ms / METER_STEADY_MS);
    m.quick += quick * (rate - m.quick);
    m.quickWeight += quick * (1.0 - m.quickWeight);
    m.steady += steady * (rate - m.steady);
    m.steadyWeight += steady * (1.0 - m.steadyWeight);
    m.moved = moved;
    m.at = now;
    m.measuredMs += ms;
}

// What to show, with left bytes still to come. Either is 0 while it isn't
// known. As often as wanted: it's the clock that moves it, not the calls.
inline void MeterRead(TransferMeter &m, unsigned long now, unsigned long long left, unsigned long long *bytesPerSec,
                      unsigned long long *secondsLeft)
{
    *bytesPerSec = 0;
    *secondsLeft = 0;
    if (m.what == 0 || m.measuredMs < METER_SPEED_AFTER_MS)
        return;

    // Nothing heard for a while is nothing moving, whatever the last few
    // readings said.
    const unsigned long quiet = now - m.at;
    const double still = quiet > METER_QUIET_MS ? (double)(quiet - METER_QUIET_MS) : 0.0;

    if (m.speedAt == 0 || now - m.speedAt >= METER_SPEED_HOLD_MS)
    {
        m.shownSpeed = (unsigned long long)(m.quick / m.quickWeight * exp(-still / METER_QUICK_MS));
        m.speedAt = now;
    }
    *bytesPerSec = m.shownSpeed;

    const double steady = m.steady / m.steadyWeight * exp(-still / METER_STEADY_MS);
    if (left == 0 || steady < 1.0 || m.measuredMs < METER_LEFT_AFTER_MS)
    {
        m.leftKnown = false;
        return;
    }
    const double target = (double)left * 1000.0 / steady;
    if (!m.leftKnown)
    {
        m.leftMs = target;
        m.secondsAt = 0;
    }
    else
    {
        const double ms = (double)(now - m.leftAt);
        m.leftMs -= ms;
        m.leftMs += (1.0 - exp(-ms / METER_LEFT_MS)) * (target - m.leftMs);
    }
    if (m.leftMs < 1000.0)
        m.leftMs = 1000.0;
    m.leftAt = now;
    m.leftKnown = true;
    if (m.secondsAt == 0 || now - m.secondsAt >= METER_SECONDS_HOLD_MS)
    {
        m.shownSeconds = (unsigned long long)(m.leftMs / 1000.0 + 0.5);
        // Kept to the second, so it's one a second and not one and a bit.
        m.secondsAt = (m.secondsAt != 0 && now - m.secondsAt < 2 * METER_SECONDS_HOLD_MS)
                          ? m.secondsAt + METER_SECONDS_HOLD_MS
                          : now;
    }
    *secondsLeft = m.shownSeconds;
}
