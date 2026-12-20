#include "command_palette.hpp"

#include <QAction>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace mikudancestudio::qt {
namespace {
QString Plain(const QString& text) {
    QString copy = text;
    copy.remove(QLatin1Char('&'));
    return copy.trimmed();
}
} // namespace

CommandPalette::CommandPalette(QWidget* parent, const std::vector<QAction*>& actions)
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
    layout->addWidget(header);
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
    filter_->setFocus();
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
    if (object == filter_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            if (list_->count()) {
                const int row = list_->currentRow();
                const int next = key->key() == Qt::Key_Down ? std::min(row + 1, list_->count() - 1)
                                                            : std::max(0, row - 1);
                list_->setCurrentRow(next);
            }
            return true;
        }
    }
    return QDialog::eventFilter(object, event);
}

} // namespace mikudancestudio::qt
