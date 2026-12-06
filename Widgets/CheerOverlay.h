#ifndef CHEEROVERLAY_H
#define CHEEROVERLAY_H

// Cheers from the customers' phones ("เชียร์จากมือถือ"): emoji that float up the screen from the
// bottom edge and fade away, with the sender's name (table) under them. Covers its host window,
// lets mouse clicks through and repaints only where the emoji are. Header-only, no Q_OBJECT.

#include <QElapsedTimer>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRandomGenerator>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <cmath>
#include <functional>

class CheerOverlay : public QWidget
{
public:
    // pixels to keep free at the bottom (e.g. the control bar); may be empty
    std::function<int()> reserveBottom;

    explicit CheerOverlay(QWidget *host) : QWidget(host)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        host->installEventFilter(this);
        clock.start();
        frame.setTimerType(Qt::PreciseTimer);
        frame.setInterval(16);
        QObject::connect(&frame, &QTimer::timeout, this, [this]() { step(); });
        hide();
    }

    void add(const QString &emoji, const QString &who)
    {
        if (emoji.isEmpty())
            return;
        while (items.size() >= kMaxItems) {         // the oldest go first
            update(items.first().last);
            items.removeFirst();
        }
        QRandomGenerator *r = QRandomGenerator::global();
        Item it;
        it.emoji = emoji;
        it.who = who.left(24);
        it.x = 0.07 + r->bounded(0.86);
        it.t0 = clock.elapsed();
        it.life = 4200 + r->bounded(1200);
        it.phase = r->bounded(6.28);
        it.scale = 0.85 + r->bounded(0.4);
        items.append(it);
        if (!isVisible()) {
            setGeometry(parentWidget()->rect());
            show();
        }
        raise();
        if (!frame.isActive())
            frame.start();
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (o == parentWidget() && (e->type() == QEvent::Resize || e->type() == QEvent::Show) && isVisible())
            setGeometry(parentWidget()->rect());
        return false;
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::Antialiasing);
        for (const Item &it : items) {
            if (it.alpha <= 0.0 || it.last.isEmpty())
                continue;
            p.setOpacity(it.alpha);
            const QPixmap &pm = emojiPixmap(it.emoji, it.size);
            const QRect er(it.last.center().x() - pm.width() / 2, it.last.top(), pm.width(), pm.height());
            p.drawPixmap(er.topLeft(), pm);
            if (!it.who.isEmpty()) {
                QFont f = font();
                f.setPixelSize(qMax(12, it.size / 4));
                f.setBold(true);
                QPainterPath path;
                const QFontMetrics fm(f);
                const int tw = fm.horizontalAdvance(it.who);
                path.addText(er.center().x() - tw / 2, er.bottom() + fm.ascent(), f, it.who);
                p.setPen(QPen(QColor(0, 0, 0, 200), qMax(3, it.size / 18), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
                p.setPen(Qt::NoPen);
                p.setBrush(Qt::white);
                p.drawPath(path);
            }
        }
    }

private:
    struct Item {
        QString emoji, who;
        double x = 0.5, phase = 0, scale = 1, alpha = 0;
        qint64 t0 = 0;
        int life = 3800;
        int size = 0;
        QRect last;             // where it was painted (emoji + name), for the next repaint
    };
    static const int kMaxItems = 30;

    void step()
    {
        const qint64 now = clock.elapsed();
        const int w = width(), h = height();
        const int bottom = h - (reserveBottom ? qMax(0, reserveBottom()) : 0);
        const int base = qMax(40, int(h * 0.1));
        for (int i = items.size() - 1; i >= 0; --i) {
            Item &it = items[i];
            const double t = double(now - it.t0) / it.life;
            if (t >= 1.0) {
                update(it.last);
                items.removeAt(i);
                continue;
            }
            const double pop = t < 0.08 ? 0.55 + 0.45 * (t / 0.08) + 0.15 * std::sin(t / 0.08 * 3.14159) : 1.0;
            it.size = qMax(16, int(base * it.scale * pop) / 2 * 2);
            it.alpha = t < 0.06 ? t / 0.06 : t > 0.72 ? (1.0 - t) / 0.28 : 1.0;
            const double rise = 1.0 - std::pow(1.0 - t, 1.6);       // fast at first, then slower
            const int cx = int(it.x * w + std::sin(it.phase + t * 7.0) * w * 0.018);
            const int top = int(bottom - it.size * 1.3 - rise * h * 0.6);
            const int nameH = it.who.isEmpty() ? 0 : qMax(12, it.size / 4) + 8;
            const int pw = int(it.size * 1.3) + 4;
            int boxW = pw;
            if (!it.who.isEmpty()) {
                QFont nf = font();
                nf.setPixelSize(qMax(12, it.size / 4));
                nf.setBold(true);
                boxW = qMax(pw, QFontMetrics(nf).horizontalAdvance(it.who) + 16);
            }
            const QRect r(cx - boxW / 2, top, boxW, pw + nameH);
            update(it.last.united(r).adjusted(-4, -4, 4, 4));
            it.last = r;
        }
        if (items.isEmpty()) {
            frame.stop();
            hide();
            cache.clear();
        }
    }

    // the emoji drawn once per size (colour emoji font of Windows)
    const QPixmap &emojiPixmap(const QString &emoji, int size)
    {
        const QString key = emoji + QLatin1Char('|') + QString::number(size);
        auto f = cache.find(key);
        if (f != cache.end())
            return f.value();
        if (cache.size() > 400)
            cache.clear();
        const int s = int(size * 1.3) + 4;
        QImage img(s, s, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        QFont font(QStringLiteral("Segoe UI Emoji"));
        font.setPixelSize(size);
        p.setFont(font);
        p.setPen(Qt::white);
        p.drawText(img.rect(), Qt::AlignCenter, emoji);
        p.end();
        return cache.insert(key, QPixmap::fromImage(img)).value();
    }

    QVector<Item> items;
    QHash<QString, QPixmap> cache;
    QElapsedTimer clock;
    QTimer frame;
};

#endif // CHEEROVERLAY_H
