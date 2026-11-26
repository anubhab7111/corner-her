// A tiny "virtual clock" so the scheduler can be tested quickly.
//
// Normal mode: now() == wall clock. We deliberately use the wall clock (not a
// monotonic timer) so that after a suspend/resume the scheduler sees the real time.
//
// Debug mode (--fast / --fake-time): now() = fakeStart + elapsed * scale.
// With --fast the scale is 60, i.e. one real second == one virtual minute, so a
// "90 minutes of active use" rule fires after 90 real seconds.
#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <optional>

namespace sakshi {

class Clock
{
public:
    static void init(double scale, std::optional<QTime> fakeStart);
    static QDateTime now();
    static double scale() { return s_scale; }
    static bool simulated() { return s_simulated; }
    // Convert a span of *virtual* milliseconds into real milliseconds for a QTimer.
    static qint64 toRealMs(qint64 virtualMs);

private:
    static inline double s_scale = 1.0;
    static inline bool s_simulated = false;
    static inline QDateTime s_base;
    static inline QElapsedTimer s_elapsed;
};

} // namespace sakshi
