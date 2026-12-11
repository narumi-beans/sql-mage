#pragma once

#include <QElapsedTimer>
#include <QFrame>
#include <QRandomGenerator>
#include <QTime>
#include <QTimer>
#include <QVector>

#include <functional>

// The little wizard that lives in the footer of a window. She picks something to do, does it, and
// picks again. Everything is driven by step(), so a test can play minutes of her day in an instant.
class MageWalker : public QFrame {
    Q_OBJECT
public:
    enum class Act {
        Idle, Walk, Cast, Miscast, Trip, Sleep, Eat, Read, Jump, TeleportOut, TeleportIn,
        DropStaff, SummonSlime, TransformFrog, MimicChest, Sweep, RoastPotato, DozeFall,
        // Sitting up dazed after a fall that left her flat.
        Recover,
        // What the database does to her day.
        SqlSuccess, SqlError, SqlBooks, DrinkTea
    };

    static constexpr int kFrameSize = 48;
    static constexpr int kFooterHeight = 54;

    // What her day asks of her at a time of day: sleep from 22:00 to 07:00, eat at 07, 12 and 19 for an
    // hour between other things, and anything else the rest of the time.
    enum class Slot { Free, Meal, Sleep };
    static Slot slotAt(const QTime &time);

    explicit MageWalker(QWidget *parent = nullptr, quint32 seed = QRandomGenerator::global()->generate());

    // The time of day she lives by; the local time unless a test says otherwise.
    void setClock(std::function<QTime()> clock) { m_now = std::move(clock); }

    // Plays `ms` milliseconds of her day.
    void advance(int ms);

    Act act() const { return m_act; }
    int x() const { return int(m_x); }
    int fireballCount() const { return m_balls.size(); }
    int frame() const;
    // The database: a connection that came up, and a statement run from the SQL editor. A statement that
    // is still running after kSqlWaitMs makes her carry books or sit down for tea until it ends.
    static constexpr int kSqlWaitMs = 1500;
public slots:
    void celebrateConnection();
    void sqlStarted();
    void sqlFinished(bool ok);
public:

    // Whether the footer shows at all: AppSettings::footerMage().
    void refresh();

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    struct Ball {
        qreal x;
        qreal y;
        int dir;
        int age;
    };

    qreal maxX() const;
    void begin(Act act);
    void chooseNext();
    void waitForSql();
    void startWalk();
    void step(int ms);
    void tick();

    Act m_act = Act::TeleportIn;
    Act m_previous = Act::Idle;
    int m_t = 0;
    int m_len = 0;
    int m_dir = 1;
    qreal m_x = 0;
    qreal m_walkLeft = 0;
    bool m_sqlBusy = false;
    bool m_sqlWaiting = false;
    int m_sqlMs = 0;
    QVector<Ball> m_balls;
    QRandomGenerator m_rng;
    std::function<QTime()> m_now = [] { return QTime::currentTime(); };
    QTimer m_timer;
    QElapsedTimer m_clock;
};
