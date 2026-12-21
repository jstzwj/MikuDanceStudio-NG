#include "after_dark_project_file_dialog.hpp"

#include "velvet/velvet_tokens.hpp"
#include "workspace_files.hpp"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QPainter>
#include <QPalette>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

#ifdef __ANDROID__
#include "android_back_guard.hpp"
#endif

namespace mikudancestudio::qt {
namespace {

constexpr int kPathRole = Qt::UserRole;
constexpr int kSecondaryRole = Qt::UserRole + 1;
constexpr int kMaxProjects = 500;

// Two-line project row: file name (middle-elided, keeping ".pmm") and the real
// relative workspace folder. Selection/hover use the After-Dark tokens; the
// view itself stays a native QListWidget for QAccessible/uiautomator nodes.
class ProjectRowDelegate final : public QStyledItemDelegate {
public:
    explicit ProjectRowDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return QSize(200, 60);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const QRectF row = QRectF(option.rect).adjusted(2, 3, -2, -3);
        if (option.state & QStyle::State_Selected) {
            painter->setPen(QPen(QColor(0xEC, 0xC9, 0xA6, 183), 1));
            painter->setBrush(QColor(0xFF, 0x5F, 0x8B, 46));
            painter->drawRoundedRect(row.adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
        } else if (option.state & QStyle::State_MouseOver) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(255, 255, 255, 13));
            painter->drawRoundedRect(row, 12, 12);
        }
        const QString name = index.data(Qt::DisplayRole).toString();
        const QString secondary = index.data(kSecondaryRole).toString();
        const qreal left = row.left() + 14;
        const qreal right = row.right() - 14;
        const int width = int(std::max<qreal>(20, right - left));
        QFont font = option.font;
        font.setPixelSize(15);
        font.setWeight(QFont::DemiBold);
        painter->setFont(font);
        painter->setPen(QColor(0xF8, 0xEE, 0xF2));
        const QFontMetrics nameMetrics(font);
        painter->drawText(QPointF(left, row.top() + 10 + nameMetrics.ascent()),
                          nameMetrics.elidedText(name, Qt::ElideMiddle, width));
        font.setPixelSize(12);
        font.setWeight(QFont::Normal);
        painter->setFont(font);
        painter->setPen(QColor(0xF8, 0xEE, 0xF2, 168));
        const QFontMetrics secondaryMetrics(font);
        painter->drawText(QPointF(left, row.top() + 32 + secondaryMetrics.ascent()),
                          secondaryMetrics.elidedText(secondary, Qt::ElideMiddle, width));
        painter->restore();
    }
};

QLabel* MakeLabel(QWidget* parent, const QString& objectName, const QString& text = QString()) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(objectName);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(false);
    return label;
}

QPushButton* MakeButton(QWidget* parent, const QString& objectName, const QString& text,
                        bool primary, const QString& accessibleName = QString()) {
    auto* button = new QPushButton(text, parent);
    button->setObjectName(objectName);
    button->setAccessibleName(accessibleName.isEmpty() ? text : accessibleName);
    button->setProperty("primary", primary);
    // Touch action height 50dp (spec 48/50): 48dp can round down to 47.7dp at
    // DPR 3 on the device; 50 leaves a safe margin over the 48dp floor.
    button->setFixedHeight(50);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

struct StatePage {
    QWidget* page = nullptr;
    QLabel* title = nullptr;
    QLabel* body = nullptr;
    QHBoxLayout* buttons = nullptr;
};

StatePage MakeStatePage(QStackedWidget* stack, const QString& name) {
    StatePage result;
    result.page = new QWidget(stack);
    result.page->setObjectName(name);
    auto* layout = new QVBoxLayout(result.page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addStretch(1);
    auto* column = new QWidget(result.page);
    column->setMaximumWidth(620);
    auto* col = new QVBoxLayout(column);
    col->setContentsMargins(12, 0, 12, 0);
    col->setSpacing(8);
    result.title = new QLabel(column);
    result.title->setObjectName(name + QStringLiteral("Title"));
    result.title->setProperty("role", QStringLiteral("stateTitle"));
    result.title->setAlignment(Qt::AlignCenter);
    result.title->setWordWrap(true);
    result.title->setTextFormat(Qt::PlainText);
    result.body = new QLabel(column);
    result.body->setObjectName(name + QStringLiteral("Body"));
    result.body->setProperty("role", QStringLiteral("stateBody"));
    result.body->setAlignment(Qt::AlignCenter);
    result.body->setWordWrap(true);
    result.body->setTextFormat(Qt::PlainText);
    col->addWidget(result.title);
    col->addWidget(result.body);
    col->addSpacing(8);
    auto* buttonsRow = new QWidget(column);
    buttonsRow->setObjectName(name + QStringLiteral("Buttons"));
    result.buttons = new QHBoxLayout(buttonsRow);
    result.buttons->setContentsMargins(0, 0, 0, 0);
    result.buttons->setSpacing(10);
    col->addWidget(buttonsRow);
    layout->addWidget(column, 0, Qt::AlignHCenter);
    layout->addStretch(1);
    stack->addWidget(result.page);
    return result;
}

} // namespace

AfterDarkProjectFileDialog::AfterDarkProjectFileDialog(QWidget* parent,
                                                       const QString& workspaceRoot,
                                                       const QString& title)
    : QFileDialog(parent, title.isEmpty() ? QStringLiteral("打开工程") : title) {
    workspaceRoot_ = workspaceRoot;
    setObjectName(QStringLiteral("editor.fileDialog"));
    setProperty("afterDarkTheme", true);
    setWindowTitle(title.isEmpty() ? QStringLiteral("打开工程") : title);
    setOption(QFileDialog::DontUseNativeDialog, true);
    setAcceptMode(QFileDialog::AcceptOpen);
    setFileMode(QFileDialog::ExistingFile);
    // W-530: the project panel is a topmost full-window modal dialog. On
    // Android Qt's Tool overlays (Velvet chrome/hud/coach/toast), a topmost
    // separate viewport or another non-modal top-level window can otherwise be
    // stacked above it; the dialog keeps the topmost flags and temporarily
    // suppresses those windows while it is visible (see below).
    // W-537: use the Dialog window type (inside the Window type mask) so Qt's
    // modal focus handling and Android's QPA treat this as the active dialog
    // window; a plain Qt::Window dialog can leave keyboard focus on the host
    // viewport while exec() is running (observed on the tablet). It is still a
    // top-level frameless topmost window parented to the editor.
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setWindowModality(Qt::ApplicationModal);
    setModal(true);
    // Remember who had activation/focus before the panel (the entry page or
    // stage); hideEvent/destructor return it explicitly because a top-level
    // dialog hiding does not reactivate its owner on every platform/QPA.
    previousActiveWindow_ = QApplication::activeWindow();
    previousFocus_ = QApplication::focusWidget();
    setMinimumSize(320, 360);
    // Hide the generic QFileDialog browser chrome (sidebar/places, look-in,
    // navigation, new folder, file type, default buttons and views). The
    // dialog shell is kept; the After-Dark content is injected below.
    const auto defaults = findChildren<QWidget*>();
    for (QWidget* widget : defaults)
        widget->hide();
    ApplyStyle();
    BuildUi();
    loadingTimer_ = new QTimer(this);
    loadingTimer_->setSingleShot(true);
    loadingTimer_->setInterval(300);
    connect(loadingTimer_, &QTimer::timeout, this, [this] {
        if (state_ == State::Loading) {
            loadingPageShown_ = true;
            ApplyState();
        }
    });
    qApp->installEventFilter(this);
}

AfterDarkProjectFileDialog::~AfterDarkProjectFileDialog() {
    if (loadingTimer_)
        loadingTimer_->stop();
    RestoreCompetingTopLevels();
    RestorePreviousFocus();
    // The background worker never captures `this`: it only writes its result
    // into a shared state object and the queued `finished` callback is bound
    // to this dialog (auto-disconnected if the dialog is already gone). So a
    // slow read that outlives the dialog is safe and the destructor must not
    // block the UI thread waiting for it.
}

QString AfterDarkProjectFileDialog::StateName() const {
    switch (state_) {
    case State::Idle:
        return QStringLiteral("idle");
    case State::Loading:
        return QStringLiteral("loading");
    case State::List:
        return QStringLiteral("list");
    case State::Empty:
        return QStringLiteral("empty");
    case State::NoResults:
        return QStringLiteral("noresults");
    case State::Error:
        return QStringLiteral("error");
    }
    return QStringLiteral("idle");
}

void AfterDarkProjectFileDialog::ApplyStyle() {
    setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette p = palette();
    p.setColor(QPalette::Window, QColor(0x16, 0x0D, 0x14));
    p.setColor(QPalette::WindowText, QColor(0xF8, 0xEE, 0xF2));
    p.setColor(QPalette::Base, QColor(0x16, 0x0D, 0x14));
    p.setColor(QPalette::AlternateBase, QColor(0x21, 0x13, 0x1C));
    p.setColor(QPalette::Text, QColor(0xF8, 0xEE, 0xF2));
    p.setColor(QPalette::Button, QColor(0x21, 0x13, 0x1C));
    p.setColor(QPalette::ButtonText, QColor(0xF8, 0xEE, 0xF2));
    p.setColor(QPalette::Highlight, QColor(0xFF, 0x5F, 0x8B));
    p.setColor(QPalette::HighlightedText, QColor(0x2A, 0x07, 0x12));
    p.setColor(QPalette::ToolTipBase, QColor(0x21, 0x13, 0x1C));
    p.setColor(QPalette::ToolTipText, QColor(0xF8, 0xEE, 0xF2));
    p.setColor(QPalette::PlaceholderText, QColor(0xF8, 0xEE, 0xF2, 128));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0xF8, 0xEE, 0xF2, 115));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0xF8, 0xEE, 0xF2, 115));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0xF8, 0xEE, 0xF2, 115));
    setPalette(p);
    setStyleSheet(QStringLiteral(R"QSS(
QFileDialog { background: #160D14; color: #F8EEF2; }
QWidget#projectDialogRoot { background: #160D14; }
QLabel { color: #F8EEF2; background: transparent; }
QLabel#projectDialogEyebrow { color: #ECC9A6; font-size: 11px; font-weight: 600; }
QLabel#projectDialogTitle { color: #F8EEF2; font-size: 22px; font-weight: 600; }
QLabel#projectDialogPath { color: rgba(248,238,242,0.80); font-size: 12px; }
QLabel#projectDialogCount { color: rgba(248,238,242,0.80); font-size: 12px; }
QLabel#projectDialogNotice { color: #FFC978; font-size: 12px; }
QLabel#projectDialogHint { color: rgba(248,238,242,0.80); font-size: 12px; }
QLabel[role="stateTitle"] { color: #F8EEF2; font-size: 20px; font-weight: 600; }
QLabel[role="stateBody"] { color: rgba(248,238,242,0.80); font-size: 13px; }
QPushButton { background: #21131C; color: #F8EEF2; border: 1px solid rgba(236,201,166,0.34);
    border-radius: 12px; padding: 0 18px; font-size: 14px; }
QPushButton:hover { background: rgba(255,95,139,0.10); }
QPushButton:pressed { background: rgba(255,95,139,0.16); }
QPushButton:focus { border: 2px solid #FFD9A0; }
QPushButton:disabled { background: rgba(255,255,255,0.06); color: rgba(248,238,242,0.52);
    border: 1px solid rgba(255,255,255,0.10); }
QPushButton[primary="true"] { background: qlineargradient(x1:0,y1:0,x2:0,y2:1,
    stop:0 #FF7C9F, stop:0.55 #FF5F8B, stop:1 #F04D7C); color: #2A0712;
    border: 1px solid #FF7C9F; font-weight: 700; }
QPushButton[primary="true"]:hover { background: #FF7C9F; }
QPushButton[primary="true"]:pressed { background: #F04D7C; }
QPushButton[primary="true"]:focus { border: 2px solid #FFD9A0; }
QPushButton[primary="true"]:disabled { background: rgba(255,255,255,0.06);
    color: rgba(248,238,242,0.52); border: 1px solid rgba(255,255,255,0.10); }
QPushButton#projectDialogClose { background: #21131C; color: #F8EEF2; padding: 0;
    font-size: 20px; border-radius: 12px; }
QPushButton#projectDialogClose:hover { background: rgba(255,95,139,0.10); }
QToolButton#projectDialogClearSearch { background: transparent; color: rgba(248,238,242,0.80);
    border: 1px solid transparent; border-radius: 10px; font-size: 18px; padding: 0; }
QToolButton#projectDialogClearSearch:hover { background: rgba(255,95,139,0.10); }
QToolButton#projectDialogClearSearch:focus { border: 2px solid #FFD9A0; }
QLineEdit#projectDialogSearch { background: rgba(255,255,255,0.045); color: #F8EEF2;
    border: 1px solid rgba(255,255,255,0.16); border-radius: 12px; padding: 0 12px;
    font-size: 14px; selection-background-color: #FF5F8B; selection-color: #2A0712; }
QLineEdit#projectDialogSearch:focus { border: 2px solid #FFD9A0; }
QListWidget#projectDialogList { background: #160D14; color: #F8EEF2; outline: 0;
    border: 1px solid rgba(236,201,166,0.20); border-radius: 12px; padding: 6px; }
QListWidget#projectDialogList:focus { border: 2px solid #FFD9A0; }
QListWidget#projectDialogList::item { border: none; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: rgba(236,201,166,0.35); border-radius: 5px;
    min-height: 32px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: rgba(236,201,166,0.35); border-radius: 5px;
    min-width: 32px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
)QSS"));
}

void AfterDarkProjectFileDialog::BuildUi() {
    root_ = new QWidget(this);
    root_->setObjectName(QStringLiteral("projectDialogRoot"));
    root_->setAttribute(Qt::WA_StyledBackground, true);
    root_->setGeometry(rect());
    auto* rootLayout = new QVBoxLayout(root_);
    rootLayout->setContentsMargins(24, 18, 24, 16);
    rootLayout->setSpacing(10);

    // Header: eyebrow + title + import + close.
    header_ = new QWidget(root_);
    header_->setObjectName(QStringLiteral("projectDialogHeader"));
    auto* headerLayout = new QHBoxLayout(header_);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(10);
    auto* titles = new QVBoxLayout();
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(2);
    eyebrow_ = MakeLabel(header_, QStringLiteral("projectDialogEyebrow"),
                         QStringLiteral("VELVET · 工作区"));
    titleLabel_ =
        MakeLabel(header_, QStringLiteral("projectDialogTitle"), QStringLiteral("打开工程"));
    titleLabel_->setAccessibleName(QStringLiteral("打开工程"));
    titles->addWidget(eyebrow_);
    titles->addWidget(titleLabel_);
    headerLayout->addLayout(titles);
    headerLayout->addStretch(1);
    importButton_ =
        MakeButton(header_, QStringLiteral("projectDialogImport"),
                   QStringLiteral("导入工作区文件夹…"), false, QStringLiteral("导入工作区文件夹"));
    // W-537: 160dp rounded to 479px/159.7dp at DPR 3 on the tablet; use 164dp
    // so real-device bounds stay >= 160dp.
    importButton_->setMinimumWidth(164);
    headerLayout->addWidget(importButton_);
    closeButton_ = new QPushButton(QStringLiteral("×"), header_);
    closeButton_->setObjectName(QStringLiteral("projectDialogClose"));
    closeButton_->setAccessibleName(QStringLiteral("关闭打开工程"));
    closeButton_->setToolTip(QStringLiteral("关闭（Esc / 返回）"));
    closeButton_->setFixedSize(50, 50);
    closeButton_->setFocusPolicy(Qt::StrongFocus);
    closeButton_->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(closeButton_);
    rootLayout->addWidget(header_);

    // Real workspace path (middle-elided; full path in aria/tooltip) + count.
    pathRow_ = new QWidget(root_);
    pathRow_->setObjectName(QStringLiteral("projectDialogPathRow"));
    auto* pathLayout = new QHBoxLayout(pathRow_);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(10);
    pathLabel_ = MakeLabel(pathRow_, QStringLiteral("projectDialogPath"));
    pathLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    pathLabel_->setMinimumWidth(40);
    pathLabel_->setToolTip(workspaceRoot_);
    pathLabel_->setAccessibleName(QStringLiteral("工作区：%1").arg(workspaceRoot_));
    countLabel_ = MakeLabel(pathRow_, QStringLiteral("projectDialogCount"));
    countLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    pathLayout->addWidget(pathLabel_, 1);
    pathLayout->addWidget(countLabel_);
    rootLayout->addWidget(pathRow_);

    noticeLabel_ = MakeLabel(root_, QStringLiteral("projectDialogNotice"),
                             QStringLiteral("工作区文件较多，仅显示前 500 个 .pmm 工程"));
    noticeLabel_->setProperty("role", QStringLiteral("status"));
    noticeLabel_->hide();
    rootLayout->addWidget(noticeLabel_);

    // Search field + independent 44x44 clear button.
    searchRow_ = new QWidget(root_);
    searchRow_->setObjectName(QStringLiteral("projectDialogSearchRow"));
    auto* searchLayout = new QHBoxLayout(searchRow_);
    searchLayout->setContentsMargins(0, 0, 0, 0);
    searchLayout->setSpacing(8);
    search_ = new QLineEdit(searchRow_);
    search_->setObjectName(QStringLiteral("projectDialogSearch"));
    search_->setAccessibleName(QStringLiteral("搜索 .pmm 工程"));
    search_->setPlaceholderText(QStringLiteral("搜索 .pmm 工程（仅当前工作区）"));
    search_->setClearButtonEnabled(false);
    search_->setFixedHeight(50);
    clearSearch_ = new QToolButton(searchRow_);
    clearSearch_->setObjectName(QStringLiteral("projectDialogClearSearch"));
    clearSearch_->setAccessibleName(QStringLiteral("清除搜索"));
    clearSearch_->setText(QStringLiteral("×"));
    clearSearch_->setFixedSize(48, 48);
    clearSearch_->setFocusPolicy(Qt::StrongFocus);
    clearSearch_->setCursor(Qt::PointingHandCursor);
    clearSearch_->hide();
    searchLayout->addWidget(search_, 1);
    searchLayout->addWidget(clearSearch_);
    rootLayout->addWidget(searchRow_);

    stack_ = new QStackedWidget(root_);
    stack_->setObjectName(QStringLiteral("projectDialogContent"));
    stack_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    rootLayout->addWidget(stack_, 1);

    idlePage_ = new QWidget(stack_);
    idlePage_->setObjectName(QStringLiteral("projectDialogIdlePage"));
    stack_->addWidget(idlePage_);

    listPage_ = new QWidget(stack_);
    listPage_->setObjectName(QStringLiteral("projectDialogListPage"));
    auto* listLayout = new QVBoxLayout(listPage_);
    listLayout->setContentsMargins(2, 0, 2, 0);
    listLayout->setSpacing(0);
    list_ = new QListWidget(listPage_);
    list_->setObjectName(QStringLiteral("projectDialogList"));
    list_->setAccessibleName(QStringLiteral("工作区中的 .pmm 工程"));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setFocusPolicy(Qt::StrongFocus);
    list_->setUniformItemSizes(true);
    list_->setSpacing(0);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setItemDelegate(new ProjectRowDelegate(list_));
    list_->setMouseTracking(true);
    list_->viewport()->setAttribute(Qt::WA_Hover, true);
    list_->setMinimumHeight(120);
    listLayout->addWidget(list_);
    stack_->addWidget(listPage_);

    // Empty workspace (copy unified with the entry/empty state).
    {
        const StatePage page = MakeStatePage(stack_, QStringLiteral("projectDialogEmptyPage"));
        emptyPage_ = page.page;
        emptyTitle_ = page.title;
        emptyBody_ = page.body;
        emptyTitle_->setText(QStringLiteral("工作区还没有工程"));
        emptyBody_->setText(QStringLiteral(
            "选择包含 .pmm 与模型、附件、贴图的文件夹，导入到应用工作区后再打开工程。"));
        emptyImportButton_ = MakeButton(emptyPage_, QStringLiteral("projectDialogEmptyImport"),
                                        QStringLiteral("导入工作区文件夹…"), true,
                                        QStringLiteral("导入工作区文件夹"));
        emptyImportButton_->setMinimumWidth(184);
        emptyCancelButton_ = MakeButton(emptyPage_, QStringLiteral("projectDialogEmptyCancel"),
                                        QStringLiteral("取消"), false);
        emptyCancelButton_->setMinimumWidth(124);
        page.buttons->addStretch(1);
        page.buttons->addWidget(emptyImportButton_);
        page.buttons->addWidget(emptyCancelButton_);
        page.buttons->addStretch(1);
    }

    // Search with no results.
    {
        const StatePage page = MakeStatePage(stack_, QStringLiteral("projectDialogNoResultsPage"));
        noResultsPage_ = page.page;
        noResultsTitle_ = page.title;
        noResultsBody_ = page.body;
        noResultsTitle_->setText(QStringLiteral("没有匹配的 .pmm 工程"));
        noResultsClearButton_ =
            MakeButton(noResultsPage_, QStringLiteral("projectDialogNoResultsClear"),
                       QStringLiteral("清除搜索"), true);
        noResultsClearButton_->setMinimumWidth(144);
        noResultsCancelButton_ =
            MakeButton(noResultsPage_, QStringLiteral("projectDialogNoResultsCancel"),
                       QStringLiteral("取消"), false);
        noResultsCancelButton_->setMinimumWidth(124);
        page.buttons->addStretch(1);
        page.buttons->addWidget(noResultsClearButton_);
        page.buttons->addWidget(noResultsCancelButton_);
        page.buttons->addStretch(1);
    }

    // Reading the workspace (=300ms only; no fake progress).
    {
        const StatePage page = MakeStatePage(stack_, QStringLiteral("projectDialogLoadingPage"));
        loadingPage_ = page.page;
        loadingLabel_ = page.body;
        page.title->hide();
        loadingLabel_->setText(QStringLiteral("正在读取工作区…"));
        page.buttons->addStretch(1);
        loadingCancelButton_ =
            MakeButton(loadingPage_, QStringLiteral("projectDialogLoadingCancel"),
                       QStringLiteral("取消"), false);
        loadingCancelButton_->setMinimumWidth(124);
        page.buttons->addWidget(loadingCancelButton_);
        page.buttons->addStretch(1);
    }

    // Workspace read error with human-readable reason.
    {
        const StatePage page = MakeStatePage(stack_, QStringLiteral("projectDialogErrorPage"));
        errorPage_ = page.page;
        errorTitle_ = page.title;
        errorBody_ = page.body;
        errorTitle_->setText(QStringLiteral("无法读取工作区"));
        errorTitle_->setProperty("role", QStringLiteral("alert"));
        retryButton_ = MakeButton(errorPage_, QStringLiteral("projectDialogRetry"),
                                  QStringLiteral("重试"), true);
        retryButton_->setMinimumWidth(124);
        errorImportButton_ = MakeButton(errorPage_, QStringLiteral("projectDialogErrorImport"),
                                        QStringLiteral("导入工作区文件夹…"), false,
                                        QStringLiteral("导入工作区文件夹"));
        errorImportButton_->setMinimumWidth(164);
        errorCancelButton_ = MakeButton(errorPage_, QStringLiteral("projectDialogErrorCancel"),
                                        QStringLiteral("取消"), false);
        errorCancelButton_->setMinimumWidth(124);
        page.buttons->addStretch(1);
        page.buttons->addWidget(retryButton_);
        page.buttons->addWidget(errorImportButton_);
        page.buttons->addWidget(errorCancelButton_);
        page.buttons->addStretch(1);
    }

    // Footer: hint + Cancel + Open.
    footer_ = new QWidget(root_);
    footer_->setObjectName(QStringLiteral("projectDialogFooter"));
    auto* footerLayout = new QHBoxLayout(footer_);
    footerLayout->setContentsMargins(0, 4, 0, 0);
    footerLayout->setSpacing(10);
    hintLabel_ = MakeLabel(footer_, QStringLiteral("projectDialogHint"),
                           QStringLiteral("选择一个工程后点击「打开」"));
    hintLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    hintLabel_->setMinimumWidth(40);
    cancelButton_ =
        MakeButton(footer_, QStringLiteral("projectDialogCancel"), QStringLiteral("取消"), false);
    cancelButton_->setMinimumWidth(124);
    openButton_ =
        MakeButton(footer_, QStringLiteral("projectDialogOpen"), QStringLiteral("打开"), true);
    openButton_->setMinimumWidth(164);
    openButton_->setEnabled(false);
    footerLayout->addWidget(hintLabel_, 1);
    footerLayout->addWidget(cancelButton_);
    footerLayout->addWidget(openButton_);
    rootLayout->addWidget(footer_);

    // Wiring.
    connect(importButton_, &QPushButton::clicked, this, [this] {
        importRequested_ = true;
        reject();
    });
    connect(emptyImportButton_, &QPushButton::clicked, this, [this] {
        importRequested_ = true;
        reject();
    });
    connect(errorImportButton_, &QPushButton::clicked, this, [this] {
        importRequested_ = true;
        reject();
    });
    for (QPushButton* button : {closeButton_, cancelButton_, emptyCancelButton_,
                                noResultsCancelButton_, loadingCancelButton_, errorCancelButton_})
        connect(button, &QPushButton::clicked, this, &QDialog::reject);
    connect(openButton_, &QPushButton::clicked, this, [this] { OpenSelected(); });
    connect(noResultsClearButton_, &QPushButton::clicked, this, [this] {
        search_->clear();
        search_->setFocus();
    });
    connect(retryButton_, &QPushButton::clicked, this, [this] { Reload(); });
    connect(clearSearch_, &QToolButton::clicked, this, [this] {
        search_->clear();
        search_->setFocus();
    });
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (clearSearch_)
            clearSearch_->setVisible(!text.isEmpty());
        if (state_ == State::List || state_ == State::NoResults || state_ == State::Empty)
            ApplySearch();
    });
    connect(list_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem*, QListWidgetItem*) { UpdateSelectionUi(); });
    connect(list_, &QListWidget::itemSelectionChanged, this, [this] { UpdateSelectionUi(); });

    setTabOrder(closeButton_, importButton_);
    setTabOrder(importButton_, search_);
    setTabOrder(search_, clearSearch_);
    setTabOrder(clearSearch_, list_);
    setTabOrder(list_, cancelButton_);
    setTabOrder(cancelButton_, openButton_);
    setTabOrder(openButton_, closeButton_);
    UpdatePathLabel();
    ApplyState();
}

void AfterDarkProjectFileDialog::UpdateSelectionUi() {
    if (!list_ || !openButton_ || !hintLabel_)
        return;
    const auto selected = list_->selectedItems();
    const bool has = state_ == State::List && !selected.isEmpty();
    openButton_->setEnabled(has);
    if (has) {
        hintLabel_->setText(QStringLiteral("已选择 %1 · 点击「打开」继续")
                                .arg(selected.first()->data(Qt::DisplayRole).toString()));
    } else {
        hintLabel_->setText(QStringLiteral("选择一个工程后点击「打开」"));
    }
}

void AfterDarkProjectFileDialog::UpdatePathLabel() {
    if (!pathLabel_)
        return;
    const int width = pathLabel_->width() > 0 ? pathLabel_->width() : 480;
    const QFontMetrics metrics(pathLabel_->font());
    const QString text = metrics.elidedText(workspaceRoot_, Qt::ElideMiddle, std::max(40, width));
    if (pathLabel_->text() != text)
        pathLabel_->setText(text);
}

void AfterDarkProjectFileDialog::Reload() {
    if (worker_)
        return;
    loadError_.clear();
    noticeLabel_->setProperty("active", false);
    noticeLabel_->hide();
    loadingPageShown_ = false;
    state_ = State::Loading;
    ApplyState();
    if (loadingTimer_)
        loadingTimer_->start(300);
    const QString root = workspaceRoot_;
    const int delay = loadDelayMs_;
    // Result is handed to the GUI thread through a shared state object; the
    // worker must not touch the dialog (it may outlive it on a slow read).
    struct LoadState {
        QStringList files;
        QString error;
    };
    auto state = std::make_shared<LoadState>();
    QThread* thread = QThread::create([state, root, delay] {
        if (delay > 0)
            QThread::msleep(unsigned(delay));
        QString error;
        QStringList files;
        const QFileInfo info(root);
        if (root.isEmpty() || !info.exists() || !info.isDir() || info.isSymLink()) {
            error = QStringLiteral("workspace-missing");
        } else if (!info.isReadable()) {
            error = QStringLiteral("workspace-unreadable");
        } else {
            files = ListWorkspaceFiles(root, {QStringLiteral(".pmm")}, 4, kMaxProjects, &error);
        }
        state->files = files;
        state->error = error;
    });
    worker_ = thread;
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    // Auto-disconnected when this dialog is destroyed; never a raw `this`
    // capture inside the worker thread.
    connect(thread, &QThread::finished, this, [this, thread, state] {
        if (worker_ == thread)
            worker_ = nullptr;
        if (state_ == State::Loading && isVisible())
            FinishLoad(state->files, state->error);
    });
    thread->start();
}

QString AfterDarkProjectFileDialog::HumanReason(const QString& error) const {
    if (error == QStringLiteral("workspace-unreadable"))
        return QStringLiteral("权限不足");
    if (error == QStringLiteral("workspace-missing"))
        return QStringLiteral("目录不可用");
    return QStringLiteral("读取失败");
}

void AfterDarkProjectFileDialog::FinishLoad(const QStringList& files, const QString& error) {
    if (loadingTimer_)
        loadingTimer_->stop();
    loadingPageShown_ = false;
    const bool fatal = !error.isEmpty() && error != QStringLiteral("workspace-entry-limit");
    if (fatal) {
        loadError_ = error;
        projects_.clear();
        visibleCount_ = 0;
        list_->clear();
        countLabel_->clear();
        errorBody_->setText(QStringLiteral("读取工作区时出错：%1。当前工程与未保存修改均保持不变。")
                                .arg(HumanReason(error)));
        state_ = State::Error;
        ApplyState();
        return;
    }
    projects_ = files;
    const bool limited = error == QStringLiteral("workspace-entry-limit");
    noticeLabel_->setProperty("active", limited);
    noticeLabel_->setVisible(limited);
    countLabel_->setText(QStringLiteral("共 %1 个 .pmm").arg(projects_.size()));
    // Leave the loading state before ApplySearch(): it refuses to filter while
    // a load is in flight.
    state_ = State::List;
    ApplySearch();
}

void AfterDarkProjectFileDialog::ApplySearch() {
    if (state_ == State::Loading || state_ == State::Idle || state_ == State::Error)
        return;
    if (!list_ || !search_)
        return;
    const QString needle = search_->text().trimmed();
    list_->blockSignals(true);
    list_->clear();
    visibleCount_ = 0;
    for (const QString& path : projects_) {
        const QFileInfo info(path);
        const QString name = info.fileName();
        if (!needle.isEmpty() && !name.contains(needle, Qt::CaseInsensitive))
            continue;
        QString secondary = QDir(workspaceRoot_).relativeFilePath(path);
        const int slash = secondary.lastIndexOf(QLatin1Char('/'));
        secondary = slash > 0 ? secondary.left(slash) : QStringLiteral("工作区");
        auto* item = new QListWidgetItem(list_);
        item->setText(name);
        item->setData(Qt::AccessibleTextRole, name + QStringLiteral("，") + secondary);
        item->setToolTip(path);
        item->setData(kPathRole, path);
        item->setData(kSecondaryRole, secondary);
        item->setSizeHint(QSize(0, 60));
        ++visibleCount_;
    }
    list_->setCurrentRow(-1);
    list_->clearSelection();
    list_->blockSignals(false);
    UpdateSelectionUi();
    if (projects_.isEmpty()) {
        state_ = State::Empty;
    } else if (visibleCount_ == 0) {
        noResultsTitle_->setText(QStringLiteral("没有匹配的 .pmm 工程"));
        QString keyword = search_->text().trimmed();
        if (keyword.size() > 32)
            keyword = keyword.left(31) + QStringLiteral("…");
        noResultsBody_->setText(
            QStringLiteral("没有找到名称包含「%1」的 .pmm 工程。试试其他关键词，或清除搜索。")
                .arg(keyword));
        state_ = State::NoResults;
    } else {
        state_ = State::List;
    }
    ApplyState();
}

void AfterDarkProjectFileDialog::ApplyState() {
    if (!stack_)
        return;
    QWidget* target = idlePage_;
    switch (state_) {
    case State::Idle:
        target = idlePage_;
        break;
    case State::Loading:
        target = loadingPageShown_ ? loadingPage_ : idlePage_;
        break;
    case State::List:
        target = listPage_;
        break;
    case State::Empty:
        target = emptyPage_;
        break;
    case State::NoResults:
        target = noResultsPage_;
        break;
    case State::Error:
        target = errorPage_;
        break;
    }
    stack_->setCurrentWidget(target);
    const bool listLike = state_ == State::List || state_ == State::NoResults;
    if (searchRow_)
        searchRow_->setVisible(listLike);
    if (importButton_)
        importButton_->setVisible(listLike);
    if (countLabel_)
        countLabel_->setVisible(listLike);
    if (footer_)
        footer_->setVisible(state_ == State::List);
    if (noticeLabel_) {
        const bool limited = noticeLabel_->property("active").toBool();
        noticeLabel_->setVisible(state_ == State::List && limited);
    }
    UpdateSelectionUi();
    if (lastState_ != state_) {
        if (state_ == State::List) {
            if (!search_->hasFocus() && !clearSearch_->hasFocus())
                list_->setFocus();
        } else if (state_ == State::Empty) {
            emptyImportButton_->setFocus();
        } else if (state_ == State::NoResults) {
            noResultsClearButton_->setFocus();
        } else if (state_ == State::Error) {
            retryButton_->setFocus();
        }
        lastState_ = state_;
    }
}

void AfterDarkProjectFileDialog::OpenSelected() {
    if (!list_ || !list_->isVisible())
        return;
    const auto selected = list_->selectedItems();
    if (selected.isEmpty())
        return;
    const QString path = selected.first()->data(kPathRole).toString();
    if (path.isEmpty())
        return;
    chosen_ = path;
    QDialog::done(int(QDialog::Accepted));
}

bool AfterDarkProjectFileDialog::eventFilter(QObject* object, QEvent* event) {
    if (event->type() == QEvent::Show) {
        // A competing top-level window (VelvetShell re-shows/raises the Tool
        // overlays on ActivationChange, or a Toast appears) while this panel
        // is visible: hide it again and stay on top (W-530).
        auto* widget = qobject_cast<QWidget*>(object);
        if (widget && widget != this && widget->isWindow() && isVisible())
            ScheduleSuppressCompeting(widget);
    } else if (event->type() == QEvent::WindowActivate && object == this) {
        if (isVisible())
            QTimer::singleShot(0, this, [this] { RaiseToTop(); });
    } else if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        // Android BACK closes silently while this dialog is the topmost
        // active modal, no matter which window received it. Checking
        // activeModalWidget() as well as isVisible() keeps this filter from
        // stealing BACK from AfterDarkModal / CommandPalette (or a nested
        // modal dialog) that is stacked above this panel (W-539). Hidden or
        // destroyed it stops consuming keys (same contract as
        // CommandPalette, W-430). Esc is deliberately NOT intercepted
        // application-wide: it is handled only by this dialog's own
        // keyPressEvent so nested popups / other windows keep their Esc.
        const bool ownsBack = isVisible() && QApplication::activeModalWidget() == this;
        if (ownsBack && key->key() == Qt::Key_Back) {
#ifdef __ANDROID__
            // W-668/W-672: the BACK KeyPress is consumed here; arm the
            // persistent release guard so the paired KeyRelease cannot fall
            // through to Qt's Android default close (which finishes the
            // Activity when the IME has just closed). KeyPress semantics are
            // unchanged.
            ArmAndroidBackReleaseGuard(1000);
#endif
            key->accept();
            reject();
            return true;
        }
        if (object == list_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            if (list_->isVisible() && !list_->selectedItems().isEmpty()) {
                key->accept();
                OpenSelected();
                return true;
            }
        }
        if (object == search_ && key->key() == Qt::Key_Down && state_ == State::List &&
            list_->count() > 0) {
            key->accept();
            list_->setFocus();
            return true;
        }
    }
    return QFileDialog::eventFilter(object, event);
}

void AfterDarkProjectFileDialog::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Back) {
#ifdef __ANDROID__
        // W-668/W-672: same guard when BACK is handled by this dialog's local
        // key handler instead of the qApp filter; Esc is not armed.
        if (event->key() == Qt::Key_Back)
            ArmAndroidBackReleaseGuard(1000);
#endif
        event->accept();
        reject();
        return;
    }
    QFileDialog::keyPressEvent(event);
}

bool AfterDarkProjectFileDialog::IsCompetingWindow(QWidget* widget) const {
    if (!widget || widget == this || !widget->isWindow())
        return false;
    if (widget->parentWidget() == this || isAncestorOf(widget))
        return false;
    for (QWidget* ancestor = parentWidget(); ancestor; ancestor = ancestor->parentWidget())
        if (ancestor == widget)
            return false;
    // Never interfere with another modal dialog or with transient menus,
    // tooltips and splash screens (they close on their own).
    if (widget->isModal())
        return false;
    const Qt::WindowType type = widget->windowType();
    if (type == Qt::Popup || type == Qt::ToolTip || type == Qt::SplashScreen)
        return false;
    // Keep the main editor window visible as the backdrop; our own topmost
    // raise() keeps the panel above it.
    const QWidget* owner = parentWidget();
    if (owner && widget == owner->window())
        return false;
    return true;
}

void AfterDarkProjectFileDialog::SuppressCompetingTopLevels(bool recordAsOriginallyVisible) {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (!widget || widget == this || !widget->isVisible() || !IsCompetingWindow(widget))
            continue;
        bool tracked = false;
        for (const SuppressedWindow& entry : suppressed_) {
            if (entry.widget == widget) {
                tracked = true;
                break;
            }
        }
        if (!tracked) {
            SuppressedWindow entry;
            entry.widget = widget;
            entry.wasVisible = recordAsOriginallyVisible;
            suppressed_.append(entry);
        }
        widget->hide();
    }
}

void AfterDarkProjectFileDialog::ScheduleSuppressCompeting(QWidget* widget) {
    if (!widget || !IsCompetingWindow(widget))
        return;
    QPointer<QWidget> guard(widget);
    QTimer::singleShot(0, this, [this, guard] {
        if (!guard || !isVisible() || !IsCompetingWindow(guard))
            return;
        if (!guard->isVisible())
            return;
        bool tracked = false;
        for (const SuppressedWindow& entry : suppressed_) {
            if (entry.widget == guard) {
                tracked = true;
                break;
            }
        }
        if (!tracked) {
            SuppressedWindow entry;
            entry.widget = guard;
            entry.wasVisible = false;
            suppressed_.append(entry);
        }
        guard->hide();
        raise();
    });
}

void AfterDarkProjectFileDialog::RestoreCompetingTopLevels() {
    const QList<SuppressedWindow> entries = suppressed_;
    suppressed_.clear();
    for (const SuppressedWindow& entry : entries) {
        QWidget* widget = entry.widget.data();
        if (!widget || !entry.wasVisible)
            continue;
        if (!widget->isVisible())
            widget->show();
        if (!widget->isVisible())
            continue;
        // W-569: on Android show() can bring the native view back below the
        // editor window (W550: the overlays were visible to Qt but painted
        // under the editor). Re-raise every restored window once; for Tool
        // overlays (Chrome/HUD/Coach/Toast) also re-raise on the next event
        // loop turn, after show() and this hideEvent have finished. Tool
        // windows do not take the Qt focus window, so this cannot steal the
        // focus that RestorePreviousFocus() restores; other window types
        // (e.g. a separate viewport) keep the single synchronous raise only.
        widget->raise();
        if (widget->windowType() == Qt::Tool) {
            QPointer<QWidget> guard(widget);
            const std::shared_ptr<int> restored = restoredToolRaises_;
            QTimer::singleShot(0, widget, [guard, restored] {
                if (guard && guard->isVisible()) {
                    guard->raise();
                    ++*restored;
                }
            });
        }
    }
}

void AfterDarkProjectFileDialog::RaiseToTop() {
    if (!isVisible())
        return;
    SuppressCompetingTopLevels(false);
    raise();
}

void AfterDarkProjectFileDialog::RestorePreviousFocus() {
    QPointer<QWidget> window = previousActiveWindow_;
    QPointer<QWidget> focus = previousFocus_;
    previousActiveWindow_.clear();
    previousFocus_.clear();
    if (window && window->isVisible()) {
        window->raise();
        window->activateWindow();
        if (focus && focus->isVisible())
            focus->setFocus(Qt::OtherFocusReason);
    }
}

void AfterDarkProjectFileDialog::hideEvent(QHideEvent* event) {
    QFileDialog::hideEvent(event);
    // Restore only windows that were visible before the panel opened (plus
    // ones that their owner re-showed while the panel was open); nothing that
    // was hidden before or first appeared during the panel is resurrected.
    RestoreCompetingTopLevels();
    RestorePreviousFocus();
}

void AfterDarkProjectFileDialog::resizeEvent(QResizeEvent* event) {
    QFileDialog::resizeEvent(event);
    if (root_)
        root_->setGeometry(rect());
    UpdatePathLabel();
}

void AfterDarkProjectFileDialog::showEvent(QShowEvent* event) {
    QFileDialog::showEvent(event);
    if (root_)
        root_->setGeometry(rect());
    QTimer::singleShot(0, this, [this] { UpdatePathLabel(); });
    if (!started_) {
        started_ = true;
        QTimer::singleShot(0, this, [this] {
            if (isVisible())
                Reload();
        });
    }
    // W-530: the panel is the topmost layer while visible. Hide competing
    // top-level windows before the first frame, raise/activate the panel, and
    // re-check once its native window exists.
    SuppressCompetingTopLevels(true);
    raise();
    QTimer::singleShot(0, this, [this] {
        if (!isVisible())
            return;
        SuppressCompetingTopLevels(false);
        raise();
        activateWindow();
    });
}

} // namespace mikudancestudio::qt
