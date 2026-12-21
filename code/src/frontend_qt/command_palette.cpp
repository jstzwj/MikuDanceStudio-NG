#include "command_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>

#ifdef __ANDROID__
#include "android_back_guard.hpp"
#endif

namespace mikudancestudio::qt {
namespace {
QString Plain(const QString& text) {
    QString copy = text;
    copy.remove(QLatin1Char('&'));
    return copy.trimmed();
}
} // namespace

bool CommandPalette::AutoFocusFilterByDefault() {
#ifdef __ANDROID__
    // W-569: see the constructor. Android IME visibility is asynchronous;
    // focusing the filter before the first show requests the IME while it is
    // still not visible, and a BACK in that window can be handled by the
    // platform and finish the Activity without ever reaching Qt's key layer.
    return false;
#else
    return true;
#endif
}

CommandPalette::CommandPalette(QWidget* parent, const std::vector<QAction*>& actions,
                               bool autoFocusFilter)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
    setObjectName("editor.commandPalette");
    setModal(true);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setFixedSize(620, 460);
    setStyleSheet(
        QStringLiteral("QDialog{background:#140a10;border:1px solid rgba(255,255,255,40);}"
                       "QLineEdit{background:rgba(255,255,255,10);color:#f8eef2;border:1px solid "
                       "rgba(255,255,255,36);border-radius:10px;padding:8px 12px;font-size:15px;}"
                       "QListWidget{background:transparent;color:#f8eef2;border:0;font-size:13px;}"
                       "QListWidget::item{height:30px;padding-left:12px;border-radius:6px;}"
                       "QListWidget::item:selected{background:rgba(255,95,139,52);color:#ffe3ec;}"
                       "QLabel{color:rgba(248,238,242,150);font-size:11px;}"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    auto* header = new QLabel(QStringLiteral("命令面板 · 输入名称过滤"), this);
    // W-403: a visible close button for touch screens (the palette used to be
    // dismissible only by Esc), 44x44 hit, accessible name for UI automation.
    auto* headerRow = new QHBoxLayout();
    headerRow->addWidget(header);
    headerRow->addStretch(1);
    close_ = new QPushButton(QStringLiteral("关闭"), this);
    close_->setObjectName(QStringLiteral("commandPalette.close"));
    close_->setAccessibleName(QStringLiteral("关闭命令面板"));
    // W-418: the device dump measured 131px = 43.7dp at DPR 3 for a 44px window
    // (window-manager rounding). Use the UI spec's recommended 48x48 so the
    // accessible bounds stay >= 44dp on every density.
    close_->setMinimumSize(48, 48);
    close_->setFixedHeight(48);
    close_->setFocusPolicy(Qt::StrongFocus);
    close_->setStyleSheet(
        QStringLiteral("QPushButton{background:rgba(255,255,255,14);color:#f8eef2;border:1px solid "
                       "rgba(236,201,166,170);border-radius:10px;padding:0 12px;font-size:13px;}"
                       "QPushButton:hover{background:rgba(255,95,139,36);}"
                       "QPushButton:focus{border:2px solid #ffd9a0;}"));
    connect(close_, &QPushButton::clicked, this, &QDialog::reject);
    headerRow->addWidget(close_);
    layout->addLayout(headerRow);
    filter_ = new QLineEdit(this);
    filter_->setObjectName("commandPalette.filter");
    filter_->setPlaceholderText(QStringLiteral("例如：保存 / 物理 / 光追 / 渲染路径"));
    filter_->setClearButtonEnabled(true);
    layout->addWidget(filter_);
    list_ = new QListWidget(this);
    list_->setObjectName("commandPalette.list");
    list_->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(list_, 1);
    auto* hint = new QLabel(
        QStringLiteral("↑↓ 选择 · 回车执行 · Esc 关闭 · 共 %1 条命令").arg(actions.size()), this);
    hint->setObjectName("commandPalette.hint");
    layout->addWidget(hint);

    for (QAction* action : actions) {
        if (!action)
            continue;
        Entry entry;
        entry.action = action;
        entry.text = Plain(action->text());
        if (entry.text.isEmpty())
            continue;
        const QString shortcut = action->shortcut().toString(QKeySequence::NativeText);
        if (!shortcut.isEmpty())
            entry.hint = shortcut;
        else if (action->property("mmdTextId").toString().startsWith(QStringLiteral("control.")))
            entry.hint = action->property("mmdTextId").toString();
        entries_.push_back(entry);
    }

    filter_->installEventFilter(this);
    connect(filter_, &QLineEdit::textChanged, this, [this] { ApplyFilter(); });
    connect(filter_, &QLineEdit::returnPressed, this, [this] {
        if (!visible_.empty())
            Choose(0);
    });
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (item)
            Choose(list_->row(item));
    });
    ApplyFilter();
    if (!visible_.empty())
        list_->setCurrentRow(0);
    if (autoFocusFilter) {
        filter_->setFocus();
    } else {
        // Leave keyboard focus on the dialog itself. No text input is focused,
        // so Android does not request the IME on open and BACK goes through
        // this dialog's normal Qt key handling (qApp filter / keyPressEvent).
        // The user taps the filter to type; from then on the verified IME
        // visible path applies (BACK hides the IME first, then closes).
        setFocusPolicy(Qt::StrongFocus);
        setFocus(Qt::OtherFocusReason);
    }
    // W-430: Android BACK can be routed by Qt to a different window than the
    // palette's right after an in-process classic -> Velvet switch and a
    // touch-closed dialog. Wrapping only keyPressEvent() is not enough then:
    // the key fell through to the Activity's default BACK (finish). Watch
    // Key_Back application-wide while this palette is visible, so whichever
    // window receives it the palette closes and the key is consumed.
    qApp->installEventFilter(this);
}

void CommandPalette::keyPressEvent(QKeyEvent* event) {
    // Android Back arrives as Qt::Key_Back; Esc closes as before.
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Back) {
#ifdef __ANDROID__
        // W-650/W-659: if this dialog-local path handles BACK (not the qApp
        // filter below), arm the persistent release guard before closing so
        // the paired KeyRelease cannot fall through to Qt's default close.
        if (event->key() == Qt::Key_Back)
            ArmAndroidBackReleaseGuard(1000);
#endif
        reject();
        event->accept();
        return;
    }
    // W-590 / F1: on Android the initial focus is the dialog itself (the
    // filter is not focused so the IME is not requested on open). The filter's
    // event filter below only handles arrows when the filter owns focus, so
    // provide the same keyboard navigation for the dialog-focused state:
    // Up/Down move the selection in the visible list and Return/Enter runs
    // the current entry (or the first entry when nothing is selected yet).
    // When the filter is focused these keys are consumed by the filter's
    // eventFilter/returnPressed and never reach this handler, so desktop
    // typing behaviour is unchanged.
    if (list_ && (event->key() == Qt::Key_Down || event->key() == Qt::Key_Up)) {
        const int count = list_->count();
        if (count > 0) {
            const int row = qBound(0, list_->currentRow(), count - 1);
            const int next =
                event->key() == Qt::Key_Down ? std::min(row + 1, count - 1) : std::max(row - 1, 0);
            list_->setCurrentRow(next);
        }
        event->accept();
        return;
    }
    if (list_ && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (list_->count() > 0)
            Choose(qBound(0, list_->currentRow(), list_->count() - 1));
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

QString CommandPalette::Filter() const {
    return filter_ ? filter_->text() : QString();
}

void CommandPalette::SetFilter(const QString& text) {
    if (!filter_)
        return;
    filter_->setText(text);
    ApplyFilter();
}

QStringList CommandPalette::VisibleTexts() const {
    QStringList texts;
    for (int row = 0; row < list_->count(); ++row)
        texts.push_back(list_->item(row)->text());
    return texts;
}

void CommandPalette::ApplyFilter() {
    const QString needle = Filter().trimmed();
    list_->clear();
    visible_.clear();
    for (int i = 0; i < int(entries_.size()); ++i) {
        const Entry& entry = entries_[std::size_t(i)];
        if (!needle.isEmpty() && !entry.text.contains(needle, Qt::CaseInsensitive) &&
            !entry.hint.contains(needle, Qt::CaseInsensitive))
            continue;
        visible_.push_back(i);
        auto* item = new QListWidgetItem(
            entry.hint.isEmpty() ? entry.text : entry.text + QStringLiteral("    ") + entry.hint,
            list_);
        item->setData(Qt::UserRole, i);
    }
    if (!visible_.empty())
        list_->setCurrentRow(0);
}

void CommandPalette::ActivateVisible(int index) {
    if (index < 0 || index >= int(visible_.size()))
        return;
    Choose(index);
}

void CommandPalette::Choose(int visibleIndex) {
    if (visibleIndex < 0 || visibleIndex >= int(visible_.size()))
        return;
    chosen_ = entries_[std::size_t(visible_[std::size_t(visibleIndex)])].action;
    accept();
}

bool CommandPalette::eventFilter(QObject* object, QEvent* event) {
#ifdef __ANDROID__
    if (event->type() == QEvent::KeyRelease) {
        auto* release = static_cast<QKeyEvent*>(event);
        if (release->key() == Qt::Key_Back) {
            // W-650: log the paired KeyRelease. Qt 6.8.3 decides the default
            // "close the focused window" on KeyRelease for BACK; this line
            // shows whether/how late the release reached the palette's qApp
            // filter and where focus was at that moment.
            const QWidget* focus = QApplication::focusWidget();
            const QWindow* window = QApplication::focusWindow();
            qInfo().noquote() << "commandPalette: KeyRelease Key_Back; receiver="
                              << (object ? object->objectName() : QStringLiteral("<null>"))
                              << "receiverClass="
                              << (object ? object->metaObject()->className() : "null")
                              << "focusWindow="
                              << (window ? window->objectName() : QStringLiteral("<null>"))
                              << "focusWidget="
                              << (focus ? focus->objectName() : QStringLiteral("<null>"))
                              << "isVisible=" << isVisible();
        }
    }
#endif
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        // W-430: consume Android Back even when it was routed to another
        // window (for example the editor host) instead of this dialog. Only
        // while visible: the palette is a stack object around exec(), so it
        // must never swallow BACK after it has closed.
        if (key->key() == Qt::Key_Back && isVisible()) {
#ifdef __ANDROID__
            // W-569: one line per BACK that actually reaches the Qt layer.
            // Its presence/absence in logcat tells us whether a device BACK
            // was delivered to Qt at all, and where Qt thought focus was.
            const QWidget* focus = QApplication::focusWidget();
            const QWindow* window = QApplication::focusWindow();
            qInfo().noquote() << "commandPalette: BACK reached qApp filter; receiver="
                              << (object ? object->objectName() : QStringLiteral("<null>"))
                              << "receiverClass="
                              << (object ? object->metaObject()->className() : "null")
                              << "focusWindow="
                              << (window ? window->objectName() : QStringLiteral("<null>"))
                              << "focusWidget="
                              << (focus ? focus->objectName() : QStringLiteral("<null>"));
            qInfo().noquote() << "commandPalette: closing by BACK; receiver="
                              << (object ? object->objectName() : QStringLiteral("<null>"))
                              << "isVisible=" << isVisible();
            // W-650/W-659: KeyPress already reached Qt and is handled here.
            // Qt's default "close the focused window" for BACK runs on the
            // paired KeyRelease (backKeyPressAccepted can be false by then),
            // so arm the persistent EditorWindow controller to swallow that
            // release and keep KeyPress semantics unchanged.
            ArmAndroidBackReleaseGuard(1000);
#endif
            key->accept();
            reject();
            return true;
        }
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            if (object == filter_) {
                if (list_->count()) {
                    const int row = list_->currentRow();
                    const int next = key->key() == Qt::Key_Down
                                         ? std::min(row + 1, list_->count() - 1)
                                         : std::max(0, row - 1);
                    list_->setCurrentRow(next);
                }
                return true;
            }
        }
    }
    return QDialog::eventFilter(object, event);
}

CommandPalette::~CommandPalette() {
#ifdef __ANDROID__
    const QWidget* focus = QApplication::focusWidget();
    const QWindow* window = QApplication::focusWindow();
    qInfo().noquote() << "commandPalette: destroyed; focusWindow="
                      << (window ? window->objectName() : QStringLiteral("<null>"))
                      << "focusWidget=" << (focus ? focus->objectName() : QStringLiteral("<null>"))
                      << "isVisible=" << isVisible();
#endif
}

} // namespace mikudancestudio::qt
