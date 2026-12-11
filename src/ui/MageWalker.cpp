#include "ui/MageWalker.h"

#include "core/AppSettings.h"

#include <QMouseEvent>
#include <QImage>
#include <QPainter>
#include <QPixmap>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace {

constexpr int kFloor = 3;
constexpr int kBallFlightOffset = 34;  // the ball's middle, below the top of the character's cell
constexpr int kTickMs = 33;
constexpr int kOneShotMs = 880;
constexpr qreal kWalkSpeed = 44;
constexpr qreal kBallSpeed = 150;
constexpr int kStumbleMs = 360;
constexpr qreal kStumbleSpeed = 40;
constexpr qreal kTripPerSecond = 0.05;
constexpr double kMiscastChance = 0.3;

using Act = MageWalker::Act;

struct Clip {
    const char *sheet;
    bool sided;  // has a _left and a _right sheet
    bool loops;
    QVector<int> ms;  // one entry per frame
    int loopFrom = 0;   // a looping clip plays the frames before this once, then repeats from here...
    int loopTo = -1;    // ...up to (not including) this frame; -1 means the last
    bool endsOnLast = false;  // the last frame is not part of the loop: it closes the action
};

constexpr int kTailMs = 600;

// The longer actions: a quarter of a second a frame, and the last one lingers.
QVector<int> acted(int frames)
{
    QVector<int> ms(frames, 250);
    ms.last() = 600;
    return ms;
}

Clip clipOf(Act act)
{
    switch (act) {
    case Act::Idle: return {"idle", false, true, QVector<int>{700, 350, 350, 700}};
    case Act::Walk: return {"walk", true, true, QVector<int>{160, 160, 160, 160}};
    case Act::Cast: return {"cast_fireball", true, false, QVector<int>{220, 220, 220, 220}};
    case Act::Miscast: return {"miscast_smoke", true, false, QVector<int>{220, 220, 220, 220}};
    case Act::Trip: return {"trip_fall", true, false, QVector<int>{160, 200, 700, 600}};
    // The last frame of the trip: sitting up with stars. The first three last no time.
    case Act::Recover: return {"trip_fall", true, false, QVector<int>{0, 0, 0, 700}};
    case Act::Sleep: return {"sleep", false, true, QVector<int>{500, 500, 900, 900}, 2};
    case Act::Eat: return {"eat_onigiri", false, true, QVector<int>{220, 220, 220, 220}, 0, 3, true};
    case Act::Read: return {"read_book", false, true, QVector<int>{220, 220, 220, 220}, 1};
    case Act::Jump: return {"jump", false, false, QVector<int>{220, 220, 220, 220}};
    case Act::TeleportOut: return {"teleport_out", false, false, QVector<int>{220, 220, 220, 220}};
    case Act::TeleportIn: return {"teleport_in", false, false, QVector<int>{220, 220, 220, 220}};
    case Act::DropStaff: return {"drop_staff", false, false, acted(8)};
    case Act::SummonSlime: return {"summon_slime", false, false, acted(8)};
    case Act::TransformFrog: return {"transform_frog", false, false, acted(8)};
    case Act::MimicChest: return {"mimic_chest", false, false, acted(8)};
    case Act::Sweep: return {"sweep", false, false, acted(8)};
    case Act::RoastPotato: return {"roast_sweet_potato", false, false, acted(8)};
    case Act::DozeFall: return {"doze_fall", false, false, acted(7)};
    case Act::SqlSuccess: return {"sql_success", false, false, acted(7)};
    case Act::SqlError: return {"sql_error", false, false, acted(7)};
    case Act::SqlBooks: return {"sql_running", false, false, acted(7)};
    case Act::DrinkTea: return {"drink_tea", false, false, acted(7)};
    }
    return {"idle", false, true, QVector<int>{700, 350, 350, 700}};
}

// The frames of a sheet, cut out once. A sheet is a row of square cells; one that is drawn at twice
// the logical size is tagged so that it stays kFrameSize big and sharp on a screen with twice the pixels.
const QVector<QPixmap> &frames(const QString &name)
{
    static QHash<QString, QVector<QPixmap>> cache;
    auto it = cache.find(name);
    if (it == cache.end()) {
        const QImage sheet = QImage(QStringLiteral(":/sprites/%1.png").arg(name)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const int cell = sheet.height();
        // The sheets were cut separately and her feet land a few pixels apart: line them up with the
        // idle pose, whose feet are at 90 of 96. The first frame always shows her (the ball does not).
        int shift = 0;
        if (cell > 0 && !name.startsWith(QLatin1String("fireball"))) {
            int bottom = -1;
            for (int y = cell - 1; y >= 0 && bottom < 0; --y)
                for (int x = 0; x < cell && bottom < 0; ++x)
                    if (qAlpha(sheet.pixel(x, y)) > 40)
                        bottom = y;
            if (bottom >= 0)
                shift = qBound(-8, 90 * cell / 96 - 1 - bottom, 8);
        }
        QVector<QPixmap> cells;
        for (int x = 0; cell > 0 && x + cell <= sheet.width(); x += cell) {
            QImage frame(cell, cell, QImage::Format_ARGB32_Premultiplied);
            frame.fill(Qt::transparent);
            QPainter painter(&frame);
            painter.drawImage(0, shift, sheet, x, 0, cell, cell);
            painter.end();
            QPixmap pixmap = QPixmap::fromImage(frame);
            pixmap.setDevicePixelRatio(qreal(cell) / MageWalker::kFrameSize);
            cells.append(pixmap);
        }
        it = cache.insert(name, cells);
    }
    return it.value();
}

int frameAt(const Clip &clip, int t, int len)
{
    const int n = int(clip.ms.size());
    if (clip.endsOnLast && t >= len - kTailMs)
        return n - 1;
    int from = 0;
    int to = n;
    if (clip.loops) {
        from = clip.loopFrom;
        to = clip.loopTo < 0 ? n : clip.loopTo;
        int intro = 0;
        for (int i = 0; i < from; ++i)
            intro += clip.ms[i];
        if (t >= intro) {
            int cycle = 0;
            for (int i = from; i < to; ++i)
                cycle += clip.ms[i];
            t = intro + (t - intro) % cycle;
        }
    }
    for (int i = 0; i < n; ++i) {
        if (t < clip.ms[i])
            return i;
        t -= clip.ms[i];
    }
    return n - 1;
}

}  // namespace

MageWalker::Slot MageWalker::slotAt(const QTime &time)
{
    const int hour = time.hour();
    if (hour >= 22 || hour < 7)
        return Slot::Sleep;
    if (hour == 7 || hour == 12 || hour == 19)
        return Slot::Meal;
    return Slot::Free;
}

MageWalker::MageWalker(QWidget *parent, quint32 seed)
    : QFrame(parent), m_rng(seed)
{
    setObjectName(QStringLiteral("mageWalker"));
    setProperty("role", "footer");
    setFixedHeight(kFooterHeight);
    setAttribute(Qt::WA_NoMousePropagation);
    m_timer.setInterval(kTickMs);
    connect(&m_timer, &QTimer::timeout, this, &MageWalker::tick);
    connect(&AppSettings::notifier(), &AppSettings::Notifier::changed, this, &MageWalker::refresh);
    m_x = m_rng.bounded(1, 200);
    begin(Act::TeleportIn);
    refresh();
}

int MageWalker::frame() const
{
    return frameAt(clipOf(m_act), m_t, m_len);
}

void MageWalker::refresh()
{
    setVisible(AppSettings::footerMage());
}

qreal MageWalker::maxX() const
{
    return qMax(0, width() - kFrameSize);
}

void MageWalker::begin(Act act)
{
    m_previous = m_act;
    m_act = act;
    m_t = 0;
    const Clip clip = clipOf(act);
    const int once = std::accumulate(clip.ms.begin(), clip.ms.end(), 0);
    switch (act) {
    case Act::Idle: m_len = m_rng.bounded(1800, 3500); break;
    case Act::Sleep: m_len = 1 << 30; break;  // until the morning: step() wakes her
    case Act::Read: m_len = m_rng.bounded(5000, 8000); break;
    case Act::Eat: m_len = (once - clip.ms.last()) * m_rng.bounded(2, 4) + kTailMs; break;
    case Act::Walk: m_len = 1 << 30; startWalk(); break;
    default: m_len = once; break;
    }
}

void MageWalker::startWalk()
{
    const qreal roomRight = maxX() - m_x;
    const qreal roomLeft = m_x;
    if (roomRight < 50)
        m_dir = -1;
    else if (roomLeft < 50)
        m_dir = 1;
    else
        m_dir = m_rng.bounded(2) ? 1 : -1;
    const qreal room = m_dir > 0 ? roomRight : roomLeft;
    m_walkLeft = qMin<qreal>(m_rng.bounded(60, 220), room);
}

void MageWalker::waitForSql()
{
    begin(m_rng.bounded(2) ? Act::SqlBooks : Act::DrinkTea);
}

void MageWalker::celebrateConnection()
{
    begin(Act::SqlSuccess);
}

void MageWalker::sqlStarted()
{
    m_sqlBusy = true;
    m_sqlWaiting = false;
    m_sqlMs = 0;
}

void MageWalker::sqlFinished(bool ok)
{
    m_sqlBusy = false;
    m_sqlWaiting = false;
    begin(ok ? Act::SqlSuccess : Act::SqlError);
}

void MageWalker::chooseNext()
{
    if (m_sqlBusy && m_sqlWaiting) {
        waitForSql();
        return;
    }
    switch (slotAt(m_now())) {
    case Slot::Sleep: begin(Act::Sleep); return;
    case Slot::Meal:
        // A meal is a bite and then something else, so that she does not look stuck on one frame.
        if (m_act != Act::Eat) {
            begin(Act::Eat);
            return;
        }
        break;
    case Slot::Free: break;
    }
    struct Option {
        Act act;
        int weight;
    };
    const Option options[] = {{Act::Walk, 30}, {Act::Idle, 14},  {Act::Cast, 12}, {Act::Read, 8},
                              {Act::Jump, 8},  {Act::TeleportOut, 6},
                              {Act::DropStaff, 6}, {Act::SummonSlime, 6}, {Act::TransformFrog, 6}, {Act::MimicChest, 6},
                              {Act::Sweep, 6}, {Act::RoastPotato, 6}, {Act::DozeFall, 6}};
    int total = 0;
    for (const Option &o : options)
        if (o.act == Act::Walk || o.act != m_act)
            total += o.weight;
    int pick = m_rng.bounded(total);
    for (const Option &o : options) {
        if (o.act != Act::Walk && o.act == m_act)
            continue;
        if (pick < o.weight) {
            if (o.act == Act::Cast && m_rng.generateDouble() < kMiscastChance)
                begin(Act::Miscast);
            else
                begin(o.act);
            return;
        }
        pick -= o.weight;
    }
    begin(Act::Idle);
}

void MageWalker::step(int ms)
{
    m_t += ms;

    if (m_sqlBusy && !m_sqlWaiting && (m_sqlMs += ms) >= kSqlWaitMs) {
        m_sqlWaiting = true;
        waitForSql();
        return;
    }

    // Leaves the staff tip, then settles to chest height: flying on at the tip's height looked too high.
    const qreal flightY = kFooterHeight - kFloor - kFrameSize + kBallFlightOffset;
    for (Ball &ball : m_balls) {
        ball.x += ball.dir * kBallSpeed * ms / 1000.0;
        ball.age += ms;
        ball.y += (flightY - ball.y) * qMin<qreal>(1.0, ms / 120.0);
    }
    m_balls.erase(std::remove_if(m_balls.begin(), m_balls.end(),
                                 [this](const Ball &b) { return b.x < -kFrameSize || b.x > width() + kFrameSize; }),
                  m_balls.end());

    bool done = m_t >= m_len;
    if (m_act == Act::Sleep && slotAt(m_now()) != Slot::Sleep)
        done = true;
    switch (m_act) {
    case Act::Trip:
        // She stumbles on in the direction she was going before she hits the ground.
        if (m_t < kStumbleMs)
            m_x = qBound<qreal>(0, m_x + m_dir * kStumbleSpeed * ms / 1000.0, maxX());
        break;
    case Act::Walk: {
        const qreal move = qMin<qreal>(m_walkLeft, kWalkSpeed * ms / 1000.0);
        m_x = qBound<qreal>(0, m_x + m_dir * move, maxX());
        m_walkLeft -= move;
        if (m_walkLeft <= 0 || m_x <= 0 || m_x >= maxX())
            done = true;
        else if (m_rng.generateDouble() < kTripPerSecond * ms / 1000.0) {
            begin(Act::Trip);
            return;
        }
        break;
    }
    default: break;
    }
    if (!done)
        return;

    if (m_act == Act::Cast) {
        // The last frame of the cast holds the ball at the tip of the staff; it flies on from there.
        m_balls.append({m_x + (m_dir > 0 ? 40 : 8), qreal(kFooterHeight - kFloor - kFrameSize + 12), m_dir, 0});
        chooseNext();
    } else if (m_act == Act::TeleportOut) {
        const qreal old = m_x;
        for (int attempt = 0; attempt < 8; ++attempt) {
            m_x = m_rng.bounded(int(maxX()) + 1);
            if (std::abs(m_x - old) >= 80)
                break;
        }
        begin(Act::TeleportIn);
    } else if (m_act == Act::DozeFall || m_act == Act::SqlBooks) {
        begin(Act::Recover);
    } else if (m_act == Act::Trip) {
        begin(Act::Idle);
    } else {
        chooseNext();
    }
}

void MageWalker::advance(int ms)
{
    while (ms > 0) {
        const int slice = qMin(ms, kTickMs);
        step(slice);
        ms -= slice;
    }
}

void MageWalker::tick()
{
    const qint64 elapsed = m_clock.restart();
    advance(int(std::clamp<qint64>(elapsed, 1, 200)));
    update();
}

void MageWalker::paintEvent(QPaintEvent *event)
{
    QFrame::paintEvent(event);
    QPainter p(this);
    const Clip clip = clipOf(m_act);
    QString name = QString::fromLatin1(clip.sheet);
    if (clip.sided)
        name += m_dir > 0 ? QStringLiteral("_right") : QStringLiteral("_left");
    const int frame = frameAt(clip, m_t, m_len);
    const int y = height() - kFloor - kFrameSize;
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawPixmap(QPoint(int(m_x), y), frames(name).value(frame));

    for (const Ball &ball : m_balls) {
        const QString ballName = ball.dir > 0 ? QStringLiteral("fireball_right") : QStringLiteral("fireball_left");
        const int ballFrame = (ball.age / 220) % 4;
        // x and y are the middle of the ball, which sits in the middle of a cell the size of a character.
        p.drawPixmap(QPoint(int(ball.x) - kFrameSize / 2, int(ball.y) - kFrameSize / 2), frames(ballName).value(ballFrame));
    }
}

void MageWalker::mousePressEvent(QMouseEvent *event)
{
    const QRect body(int(m_x), height() - kFloor - kFrameSize, kFrameSize, kFrameSize);
    const bool busy = m_act == Act::TeleportOut || m_act == Act::TeleportIn || m_act == Act::Trip || m_act == Act::Jump;
    if (event->button() == Qt::LeftButton && body.contains(event->position().toPoint()) && !busy) {
        begin(Act::Jump);
        update();
    }
}

void MageWalker::showEvent(QShowEvent *)
{
    m_clock.start();
    m_timer.start();
}

void MageWalker::hideEvent(QHideEvent *)
{
    m_timer.stop();
}

void MageWalker::resizeEvent(QResizeEvent *)
{
    m_x = qMin(m_x, maxX());
}
