#pragma once
// Ctrl+K command palette. The Velvet takeover hides the menu bar, so every
// menu command needs a searchable entry point that keeps the old labels.
#include <QDialog>
#include <QString>
#include <QStringList>
#include <vector>

class QAction;
class QKeyEvent;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace mikudancestudio::qt {

class CommandPalette final : public QDialog {
public:
    // W-569: `autoFocusFilter` defaults to false on Android. The first show
    // must not focus the text field and request the IME before Android can
    // show it: BACK during that window can finish the Activity instead of
    // reaching this palette. Tests can pass false to exercise that policy on
    // every platform.
    CommandPalette(QWidget* parent, const std::vector<QAction*>& actions,
                   bool autoFocusFilter = AutoFocusFilterByDefault());
    ~CommandPalette() override;
    QAction* Chosen() const { return chosen_; }
    int EntryCount() const { return int(entries_.size()); }
    int VisibleCount() const { return int(visible_.size()); }
    QString Filter() const;
    void SetFilter(const QString& text);
    QStringList VisibleTexts() const;
    // Activates the n-th visible entry and accepts the dialog.
    void ActivateVisible(int index);
    // W-403: visible touch-reachable close button (>= 44 logical px).
    QPushButton* CloseButton() const { return close_; }

protected:
    bool eventFilter(QObject*, QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    static bool AutoFocusFilterByDefault();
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
    QPushButton* close_ = nullptr;
    QAction* chosen_ = nullptr;
};

} // namespace mikudancestudio::qt
