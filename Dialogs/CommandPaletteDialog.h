#ifndef COMMANDPALETTEDIALOG_H
#define COMMANDPALETTEDIALOG_H

// Modern Command Palette ("คำสั่งทั้งหมด"): searchable, categorized quick launcher for every
// menu action and shortcut across the application. Header-only, no Q_OBJECT.

#include <QApplication>
#include <QButtonGroup>
#include <QDialog>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <functional>
#include <vector>

#include "Widgets/MenuIcons.h"

struct PaletteCommand {
    QString title;
    QString category;
    QString shortcut;
    QString keywords;
    MenuIcons::Kind icon = MenuIcons::Settings;
    QColor iconColor;
    std::function<void()> run;
};

class CommandPaletteDelegate : public QStyledItemDelegate
{
public:
    explicit CommandPaletteDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(0, 48);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);

        const QRect r = opt.rect.adjusted(2, 2, -2, -2);
        const bool selected = opt.state & QStyle::State_Selected;
        const bool hover = opt.state & QStyle::State_MouseOver;

        if (selected) {
            p->setPen(QPen(QColor("#334155"), 1));
            p->setBrush(QColor("#1e293b"));
            p->drawRoundedRect(r, 7, 7);
            p->setPen(Qt::NoPen);
            p->setBrush(QColor("#38bdf8"));
            p->drawRoundedRect(QRect(r.left() + 1, r.top() + 8, 4, r.height() - 16), 2, 2);
        } else if (hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor("#162032"));
            p->drawRoundedRect(r, 7, 7);
        }

        const QIcon ic = idx.data(Qt::DecorationRole).value<QIcon>();
        const QString title = idx.data(Qt::DisplayRole).toString();
        const QString shortcut = idx.data(Qt::UserRole + 1).toString();
        const QString category = idx.data(Qt::UserRole + 2).toString();

        // Icon on the left
        const int iconSize = 22;
        const int iconX = r.left() + 14;
        const int iconY = r.center().y() - iconSize / 2;
        if (!ic.isNull())
            ic.paint(p, QRect(iconX, iconY, iconSize, iconSize));

        // Category label on the far right
        QFont catFont(QStringLiteral("Leelawadee UI"), 9);
        catFont.setStyleHint(QFont::SansSerif);
        p->setFont(catFont);
        const QFontMetrics fmCat(catFont);
        const int catW = category.isEmpty() ? 0 : qMin(140, fmCat.horizontalAdvance(category) + 12);
        int rightEdge = r.right() - 14;

        if (catW > 0) {
            const QRect catRect(rightEdge - catW, r.top(), catW, r.height());
            p->setPen(selected ? QColor("#7dd3fc") : QColor("#64748b"));
            p->drawText(catRect, Qt::AlignRight | Qt::AlignVCenter, category);
            rightEdge -= (catW + 12);
        }

        // Keycap badges to the left of category
        if (!shortcut.isEmpty()) {
            QFont keyFont(QStringLiteral("Leelawadee UI"), 9, QFont::Bold);
            p->setFont(keyFont);
            const QFontMetrics fmKey(keyFont);
            const QStringList keys = shortcut.split('+', Qt::SkipEmptyParts);
            for (int i = keys.size() - 1; i >= 0; --i) {
                const QString k = keys[i].trimmed();
                const int kw = qMax(26, fmKey.horizontalAdvance(k) + 14);
                const int kh = 24;
                const QRect kr(rightEdge - kw, r.center().y() - kh / 2, kw, kh);
                p->setPen(QPen(QColor("#475569"), 1));
                p->setBrush(QColor("#0b1120"));
                p->drawRoundedRect(kr, 4, 4);
                p->setPen(QColor("#e2e8f0"));
                p->drawText(kr, Qt::AlignCenter, k);
                rightEdge -= (kw + 5);
            }
            rightEdge -= 8;
        }

        // Command title
        QFont titleFont(QStringLiteral("Leelawadee UI"), 11, selected ? QFont::Bold : QFont::Normal);
        titleFont.setStyleHint(QFont::SansSerif);
        p->setFont(titleFont);
        p->setPen(selected ? QColor("#ffffff") : QColor("#f1f5f9"));
        const int titleLeft = iconX + iconSize + 12;
        const int titleW = qMax(80, rightEdge - titleLeft);
        const QString elided = QFontMetrics(titleFont).elidedText(title, Qt::ElideRight, titleW);
        p->drawText(QRect(titleLeft, r.top(), titleW, r.height()), Qt::AlignLeft | Qt::AlignVCenter, elided);

        p->restore();
    }
};

class CommandPaletteDialog : public QDialog
{
public:
    CommandPaletteDialog(QWidget *parent, std::vector<PaletteCommand> cmds)
        : QDialog(parent), commands(std::move(cmds))
    {
        setObjectName(QStringLiteral("CommandPaletteDialog"));
        setWindowTitle(QString::fromUtf8("คำสั่งทั้งหมด - PTHK Karaoke"));
        setMinimumSize(700, 520);
        resize(780, 590);

        QPalette dp;
        dp.setColor(QPalette::Window, QColor("#0b1120"));
        dp.setColor(QPalette::WindowText, QColor("#f8fafc"));
        dp.setColor(QPalette::Base, QColor("#0f172a"));
        dp.setColor(QPalette::Text, QColor("#f8fafc"));
        dp.setColor(QPalette::Button, QColor("#131c2e"));
        dp.setColor(QPalette::ButtonText, QColor("#f8fafc"));
        setPalette(dp);

        setStyleSheet(QStringLiteral(
            "#CommandPaletteDialog, #CommandPaletteDialog * { font-family: 'Leelawadee UI', 'Segoe UI', 'Tahoma', sans-serif; }"
            "#CommandPaletteDialog { background-color: #0b1120; color: #f8fafc; }"
            "#CommandPaletteDialog QLabel { background: transparent; color: #f8fafc; }"
            "#CommandPaletteDialog QLineEdit#paletteSearch {"
            "  background-color: #070b14; color: #f8fafc; border: 2px solid #334155;"
            "  border-radius: 8px; padding: 8px 14px; font-size: 12pt;"
            "}"
            "#CommandPaletteDialog QLineEdit#paletteSearch:focus { border-color: #38bdf8; background-color: #0f172a; }"
            "#CommandPaletteDialog QPushButton.catPill {"
            "  background-color: #131c2e; color: #94a3b8; border: 1px solid #1e293b;"
            "  border-radius: 14px; padding: 4px 12px; font-size: 9.5pt; font-weight: bold;"
            "}"
            "#CommandPaletteDialog QPushButton.catPill:hover { background-color: #1e293b; color: #f8fafc; }"
            "#CommandPaletteDialog QPushButton.catPill:checked { background-color: #0284c7; color: #ffffff; border-color: #38bdf8; }"
            "#CommandPaletteDialog QListWidget#paletteList, #CommandPaletteDialog QListWidget#paletteList > QWidget {"
            "  background-color: #0f172a; border: 1px solid #1e293b; border-radius: 8px;"
            "  padding: 6px; outline: none;"
            "}"
            "#CommandPaletteDialog QScrollBar:vertical { background: #070b14; width: 8px; border-radius: 4px; }"
            "#CommandPaletteDialog QScrollBar::handle:vertical { background: #334155; min-height: 24px; border-radius: 4px; }"
            "#CommandPaletteDialog QScrollBar::handle:vertical:hover { background: #475569; }"
        ));

        QVBoxLayout *root = new QVBoxLayout(this);
        root->setContentsMargins(16, 14, 16, 14);
        root->setSpacing(10);

        // Search box
        searchEdit = new QLineEdit(this);
        searchEdit->setObjectName(QStringLiteral("paletteSearch"));
        searchEdit->setPlaceholderText(QString::fromUtf8("พิมพ์ชื่อคำสั่ง เมนู หรือปุ่มลัด (เช่น มิกเซอร์, จอที่สอง, ตัดเสียง, คลังเพลง)..."));
        searchEdit->setClearButtonEnabled(true);
        searchEdit->installEventFilter(this);
        root->addWidget(searchEdit);

        // Category pills
        QHBoxLayout *catLay = new QHBoxLayout();
        catLay->setSpacing(6);
        catGroup = new QButtonGroup(this);
        catGroup->setExclusive(true);

        QStringList cats;
        cats << QString::fromUtf8("ทั้งหมด");
        for (const auto &c : commands) {
            if (!c.category.isEmpty() && !cats.contains(c.category))
                cats << c.category;
        }
        for (int i = 0; i < cats.size(); ++i) {
            QPushButton *b = new QPushButton(cats[i], this);
            b->setProperty("class", QStringLiteral("catPill"));
            b->setCheckable(true);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            b->setMinimumHeight(28);
            b->setMaximumHeight(28);
            if (i == 0)
                b->setChecked(true);
            catGroup->addButton(b, i);
            catLay->addWidget(b);
            catButtons << b;
        }
        catLay->addStretch(1);
        root->addLayout(catLay);

        // Command list
        list = new QListWidget(this);
        list->setObjectName(QStringLiteral("paletteList"));
        list->viewport()->setAutoFillBackground(false);
        list->setItemDelegate(new CommandPaletteDelegate(list));
        list->setMouseTracking(true);
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list->installEventFilter(this);
        root->addWidget(list, 1);

        // Footer legend
        QLabel *footer = new QLabel(QString::fromUtf8(
            "<style>.k{background:#1e293b;color:#e2e8f0;border:1px solid #475569;border-radius:4px;padding:1px 6px;font-weight:bold;}</style>"
            "<span style='color:#94a3b8; font-size:9.5pt;'>"
            "<span class='k'>↵</span> ทำคำสั่ง &nbsp;&nbsp; "
            "<span class='k'>↑</span> <span class='k'>↓</span> เลือก &nbsp;&nbsp; "
            "<span class='k'>Tab</span> สลับหมวด &nbsp;&nbsp; "
            "<span class='k'>Esc</span> ปิด"
            "</span>"
        ), this);
        footer->setTextFormat(Qt::RichText);
        root->addWidget(footer);

        connect(searchEdit, &QLineEdit::textChanged, this, [this]() { rebuild(); });
        connect(catGroup, QOverload<int>::of(&QButtonGroup::buttonClicked), this, [this](int) { rebuild(); });
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) { triggerItem(it); });

        rebuild();
        searchEdit->setFocus();
    }

    std::function<void()> chosenAction() const { return chosen; }

protected:
    bool eventFilter(QObject *obj, QEvent *e) override
    {
        if (e->type() == QEvent::KeyPress) {
            QKeyEvent *ke = static_cast<QKeyEvent *>(e);
            if (ke->key() == Qt::Key_Down) {
                moveSelection(1);
                return true;
            }
            if (ke->key() == Qt::Key_Up) {
                moveSelection(-1);
                return true;
            }
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                triggerItem(list->currentItem());
                return true;
            }
            if (ke->key() == Qt::Key_Tab) {
                const int next = (catGroup->checkedId() + 1) % qMax(1, catButtons.size());
                if (next >= 0 && next < catButtons.size()) {
                    catButtons[next]->setChecked(true);
                    rebuild();
                }
                return true;
            }
            if (ke->key() == Qt::Key_Backtab) {
                const int prev = (catGroup->checkedId() - 1 + catButtons.size()) % qMax(1, catButtons.size());
                if (prev >= 0 && prev < catButtons.size()) {
                    catButtons[prev]->setChecked(true);
                    rebuild();
                }
                return true;
            }
            if (obj == list && !ke->text().isEmpty() && ke->modifiers() == Qt::NoModifier) {
                searchEdit->setFocus();
                QApplication::sendEvent(searchEdit, ke);
                return true;
            }
        }
        return QDialog::eventFilter(obj, e);
    }

private:
    void rebuild()
    {
        const QString q = searchEdit->text().trimmed().toLower();
        const int catId = catGroup->checkedId();
        const QString activeCat = (catId > 0 && catId < catButtons.size()) ? catButtons[catId]->text() : QString();

        list->clear();
        for (int i = 0; i < int(commands.size()); ++i) {
            const PaletteCommand &c = commands[i];
            if (!activeCat.isEmpty() && c.category != activeCat)
                continue;
            if (!q.isEmpty()) {
                const bool hit = c.title.toLower().contains(q)
                              || c.category.toLower().contains(q)
                              || c.shortcut.toLower().contains(q)
                              || c.keywords.toLower().contains(q);
                if (!hit)
                    continue;
            }
            QListWidgetItem *it = new QListWidgetItem(list);
            const QColor col = c.iconColor.isValid() ? c.iconColor : MenuIcons::defaultAccent(c.icon);
            it->setIcon(MenuIcons::make(c.icon, col));
            it->setData(Qt::DisplayRole, c.title);
            it->setData(Qt::UserRole, i);
            it->setData(Qt::UserRole + 1, c.shortcut);
            it->setData(Qt::UserRole + 2, c.category);
        }
        if (list->count() > 0)
            list->setCurrentRow(0);
    }

    void moveSelection(int delta)
    {
        if (list->count() == 0)
            return;
        const int cur = list->currentRow();
        const int next = qBound(0, (cur < 0 ? 0 : cur) + delta, list->count() - 1);
        list->setCurrentRow(next);
        list->scrollToItem(list->item(next));
    }

    void triggerItem(QListWidgetItem *it)
    {
        if (!it)
            return;
        const int idx = it->data(Qt::UserRole).toInt();
        if (idx >= 0 && idx < int(commands.size())) {
            chosen = commands[idx].run;
            accept();
        }
    }

    std::vector<PaletteCommand> commands;
    std::function<void()> chosen;
    QLineEdit *searchEdit = nullptr;
    QListWidget *list = nullptr;
    QButtonGroup *catGroup = nullptr;
    QList<QPushButton *> catButtons;
};

#endif // COMMANDPALETTEDIALOG_H
