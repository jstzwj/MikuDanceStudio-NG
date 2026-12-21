#pragma once
// W-489 / P0-14 (0.0.10 A): After-Dark/Velvet reskin of the in-app Qt file
// dialog used for "打开工程" on Android Velvet only. It keeps the QFileDialog
// shell (objectName editor.fileDialog, non-native) but hides the generic
// browser chrome and injects the required workspace project states. Classic
// file dialogs, save dialogs and desktop Velvet never construct this class.
#include <QFileDialog>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <memory>

class QHideEvent;
class QLabel;
class QKeyEvent;
class QLineEdit;
class QListWidget;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QStackedWidget;
class QThread;
class QTimer;
class QToolButton;
class QWidget;

namespace mikudancestudio::qt {

class AfterDarkProjectFileDialog final : public QFileDialog {
public:
    explicit AfterDarkProjectFileDialog(QWidget* parent, const QString& workspaceRoot,
                                        const QString& title = QStringLiteral("打开工程"));
    ~AfterDarkProjectFileDialog() override;

    // Selected .pmm path after exec() returned Accepted (empty otherwise).
    QString SelectedPath() const { return chosen_; }
    // True when the user asked for "导入工作区文件夹…"; the caller closes the
    // dialog, runs the existing SAF import and lets it reopen the chooser.
    bool ImportRequested() const { return importRequested_; }
    int ProjectTotal() const { return projects_.size(); }
    int ProjectVisible() const { return visibleCount_; }
    // "idle", "loading", "list", "empty", "noresults", "error".
    QString StateName() const;
    QString WorkspacePath() const { return workspaceRoot_; }
    // Re-read the workspace (also used by the error page's "重试").
    void Reload();
    // Test/tuning hook: delay the background workspace read by `milliseconds`
    // (default 0 = no artificial delay). Used to exercise the loading page and
    // closing/destroying the dialog while a read is still in flight.
    void SetLoadDelayForTest(int milliseconds) { loadDelayMs_ = milliseconds; }
    // Test hook (W-569): number of deferred raise() calls performed on
    // restored Qt::Tool overlays after the panel closed. Offscreen cannot prove
    // real Android Z order, but this verifies that the queued re-raise path
    // actually ran (and did not touch hidden/new windows).
    int RestoredToolRaiseCountForTest() const { return *restoredToolRaises_; }

    QLineEdit* SearchEdit() const { return search_; }
    QListWidget* ProjectList() const { return list_; }
    QPushButton* OpenButton() const { return openButton_; }
    QPushButton* CancelButton() const { return cancelButton_; }
    QPushButton* ImportButton() const { return importButton_; }
    QPushButton* CloseButton() const { return closeButton_; }

protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    enum class State {
        Idle,
        Loading,
        List,
        Empty,
        NoResults,
        Error
    };
    struct SuppressedWindow {
        QPointer<QWidget> widget;
        bool wasVisible = false;
    };
    void BuildUi();
    void ApplyStyle();
    void StartLoad();
    void FinishLoad(const QStringList& files, const QString& error);
    void ApplySearch();
    void ApplyState();
    void OpenSelected();
    void UpdateSelectionUi();
    void UpdatePathLabel();
    QString HumanReason(const QString& error) const;
    bool IsCompetingWindow(QWidget* widget) const;
    void SuppressCompetingTopLevels(bool recordAsOriginallyVisible);
    void ScheduleSuppressCompeting(QWidget* widget);
    void RestoreCompetingTopLevels();
    void RaiseToTop();
    void RestorePreviousFocus();

    State state_ = State::Idle;
    State lastState_ = State::Idle;
    bool loadingPageShown_ = false;
    bool started_ = false;
    bool importRequested_ = false;
    QString workspaceRoot_;
    QStringList projects_;
    int visibleCount_ = 0;
    QString chosen_;
    QString loadError_;
    QThread* worker_ = nullptr;
    int loadDelayMs_ = 0;
    QList<SuppressedWindow> suppressed_;
    QPointer<QWidget> previousActiveWindow_;
    QPointer<QWidget> previousFocus_;
    std::shared_ptr<int> restoredToolRaises_ = std::make_shared<int>(0);

    QWidget* root_ = nullptr;
    QWidget* header_ = nullptr;
    QWidget* pathRow_ = nullptr;
    QWidget* searchRow_ = nullptr;
    QWidget* footer_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QWidget* idlePage_ = nullptr;
    QWidget* listPage_ = nullptr;
    QWidget* emptyPage_ = nullptr;
    QWidget* noResultsPage_ = nullptr;
    QWidget* loadingPage_ = nullptr;
    QWidget* errorPage_ = nullptr;
    QLabel* eyebrow_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* pathLabel_ = nullptr;
    QLabel* countLabel_ = nullptr;
    QLabel* noticeLabel_ = nullptr;
    QLabel* hintLabel_ = nullptr;
    QLabel* emptyTitle_ = nullptr;
    QLabel* emptyBody_ = nullptr;
    QLabel* noResultsTitle_ = nullptr;
    QLabel* noResultsBody_ = nullptr;
    QLabel* loadingLabel_ = nullptr;
    QLabel* errorTitle_ = nullptr;
    QLabel* errorBody_ = nullptr;
    QLineEdit* search_ = nullptr;
    QToolButton* clearSearch_ = nullptr;
    QListWidget* list_ = nullptr;
    QPushButton* importButton_ = nullptr;
    QPushButton* closeButton_ = nullptr;
    QPushButton* openButton_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    QPushButton* emptyImportButton_ = nullptr;
    QPushButton* emptyCancelButton_ = nullptr;
    QPushButton* noResultsClearButton_ = nullptr;
    QPushButton* noResultsCancelButton_ = nullptr;
    QPushButton* loadingCancelButton_ = nullptr;
    QPushButton* retryButton_ = nullptr;
    QPushButton* errorImportButton_ = nullptr;
    QPushButton* errorCancelButton_ = nullptr;
    QTimer* loadingTimer_ = nullptr;
};

} // namespace mikudancestudio::qt
