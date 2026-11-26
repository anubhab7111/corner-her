#include "Clock.h"

#include <cmath>

namespace sakshi {

void Clock::init(double scale, std::optional<QTime> fakeStart)
{
    s_scale = scale > 0 ? scale : 1.0;
    s_simulated = s_scale != 1.0 || fakeStart.has_value();
    s_base = fakeStart ? QDateTime(QDate::currentDate(), *fakeStart) : QDateTime::currentDateTime();
    s_elapsed.start();
}

QDateTime Clock::now()
{
    if (!s_simulated)
        return QDateTime::currentDateTime();
    return s_base.addMSecs(static_cast<qint64>(s_elapsed.elapsed() * s_scale));
}

qint64 Clock::toRealMs(qint64 virtualMs)
{
    return std::max<qint64>(1, std::llround(virtualMs / s_scale));
}

} // namespace sakshi
