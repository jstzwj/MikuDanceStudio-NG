#pragma once
// Ctrl+K command palette. The Velvet takeover hides the menu bar, so every
// menu command needs a searchable entry point that keeps the old labels.
#include <QDialog>
#include <QString>
#include <QStringList>
#include <vector>

class QAction;
class QLineEdit;
class QListWidget;

namespace mikudancestudio::qt {

class CommandPalette final : public QDialog {
public:
    CommandPalette(QWidget* parent, const std::vector<QAction*>& actions);
    QAction* Chosen() const { return chosen_; }
    int EntryCount() const { return int(entries_.size()); }
    int VisibleCount() const { return int(visible_.size()); }
    QString Filter() const;
    void SetFilter(const QString& text);
    QStringList VisibleTexts() const;
    // Activates the n-th visible entry and accepts the dialog.
    void ActivateVisible(int index);

protected:
    bool eventFilter(QObject*, QEvent*) override;

private:
    struct Entry {
        QAction* action = nullptr;
        QString text;
        QString hint;
    };
    void ApplyFilter();
    void Choose(int visibleIndex);
    std::vector<Entry> entries_;
    std::vector<int> visible_;
    QLineEdit* filter_ = nullptr;
    QListWidget* list_ = nullptr;
    QAction* chosen_ = nullptr;
};

} // namespace mikudancestudio::qt
