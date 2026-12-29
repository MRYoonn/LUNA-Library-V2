// SPDX-License-Identifier: MIT
// Native Editor sessions: ownership and close flow validated by Astra's proof.
#include "lunatabs.h"
#include "lunaperformance.h"
#include "lunalibrary.h"
#include "lunareadertoolbar.h"
#include "lunaupdater.h"
#include "lunapdfassociation.h"
#include "lunatabmoon.h"
#include "lunabibliography.h"
#include <QHash>
#include "lunadocumentclaim.h"
#include "lunawindowrelay.h"
#include "lunasidecarpaths.h"
#include "pdfeditormainwindow.h"
#include "pdfprogramcontroller.h"
#include "pdfdrawwidget.h"
#include "pdfdrawspacecontroller.h"
#include <QApplication>
#include <QSplitter>
#include <QAbstractNativeEventFilter>
#include <QAction>
#include <QCloseEvent>
#include <QDialog>
#include <QDesktopServices>
#include <QUrl>
#include <QDockWidget>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenuBar>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QUrl>
#include <QKeySequence>
#include <QKeyEvent>
#include <QScopedValueRollback>
#include <QSettings>
#include <QPointer>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTimer>
#include <QToolBar>
#include <QStatusBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <memory>
#include <vector>

#include <QAbstractButton>
#include <QClipboard>
#include <QToolTip>
#include <QScrollBar>
#include "pdfwidgettool.h"
#include <QElapsedTimer>
#include <QDateTime>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QPixmap>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QLabel>
#include <QListWidget>
#include <QListView>
#include <QMouseEvent>
#include <QPushButton>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QScreen>
#include <QSpinBox>
#include <QComboBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QFontMetrics>
#include <QFontInfo>
#include <QThread>
#include <QMutex>
#include <QMutexLocker>
#include <QWindow>
#include <QtMath>
#include "pdfwidgetannotation.h"
#include "pdfcompiler.h"
#include "pdftextlayout.h"
#include <stdexcept>
#include <algorithm>
#include <cstdio>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace luna {
using Editor = pdfviewer::PDFEditorMainWindow;
// Opt-in collector writes only the fixed numeric stage schema, never Qt
// warnings, filenames or document contents. One handler serializes all DLLs.
static void installPerformanceCollector() {
    const QString path = qEnvironmentVariable("LUNA_PERF_LOG");
    if (path.isEmpty()) return;
    qputenv("LUNA_PERF", "1");
    static QMutex mutex;
    static QString outputPath;
    static QtMessageHandler previous = nullptr;
    outputPath = path;
    previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context, const QString& message) {
        if (message.startsWith(QStringLiteral("LUNA_PERF {"))) {
            QMutexLocker lock(&mutex);
            QFile output(outputPath);
            if (output.open(QIODevice::WriteOnly | QIODevice::Append)) {
                output.write(message.mid(10).toUtf8()); output.write("\n");
            }
        }
        if (previous) previous(type, context, message);
        else std::fprintf(stderr, "%s\n", qPrintable(message));
    });
}
// Presentation only: bound the entire tab, including its icon and close button.
class CompactPdfTabBar final : public QTabBar {
public:
    using QTabBar::QTabBar;
protected:
    QSize tabSizeHint(int index) const override {
        Q_UNUSED(index);
        return {192, 41};
    }
    QSize minimumTabSizeHint(int) const override { return {88, 41}; }
};
class PdfTabs final : public QTabWidget {
public:
    explicit PdfTabs(QWidget* parent) : QTabWidget(parent) { setTabBar(new CompactPdfTabBar(this)); }
};
struct Session {
    QPointer<Editor> editor;
    QString identity;
    bool loading = false, dispatchingOpen = false;
    bool observedDocument = false;
    std::unique_ptr<DocumentClaim> claim, saveClaim;
};
class NativeTabs final : public QMainWindow, public QAbstractNativeEventFilter {
public:
    ~NativeTabs() override {
        unbindCommonReaderToolbar(*this);
        trace("shell-destroy"); poll_.stop(); qApp->removeEventFilter(this);
        qApp->removeNativeEventFilter(this);
        QObject::disconnect(qApp, nullptr, this, nullptr);
        for (auto* editor : findChildren<Editor*>()) {
            QObject::disconnect(editor, nullptr, this, nullptr);
            QObject::disconnect(editor->getProgramController(), nullptr, this, nullptr);
        }
    }
    NativeTabs() {
        setObjectName(QStringLiteral("LunaNativeTabs"));
        qApp->installNativeEventFilter(this);
        setWindowTitle(QStringLiteral("LUNA Library"));
        setWindowIcon(QApplication::windowIcon());
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { setProperty("LunaAboutToQuit", property("LunaAboutToQuit").toInt() + 1); trace("about-to-quit"); });
        connect(qApp, &QGuiApplication::lastWindowClosed, this, [this] { trace("last-window-closed"); });
        // QMainWindow::restoreState in Qt 6.11 searches recursively. A legacy
        // window/state can therefore register the initial Editor's mainToolBar
        // in BOTH main-window layouts without reparenting it. Deleting that
        // Editor leaves a QWidgetItem in the shell pointing at a freed toolbar.
        // Keep sessions outside the shell's QObject tree until its own layout
        // restoration is complete; addWidget below then transfers ownership.
        auto unattachedTabs = std::make_unique<PdfTabs>(nullptr);
        tabs_ = unattachedTabs.get(); tabs_->setObjectName(QStringLiteral("LunaPdfTabs"));
        tabs_->setTabsClosable(true); tabs_->setDocumentMode(true); tabs_->setMovable(true);
        tabs_->setElideMode(Qt::ElideMiddle);
        tabs_->tabBar()->setObjectName(QStringLiteral("LunaPdfTabBar"));
        tabs_->tabBar()->setDrawBase(false); // Qt native tab-base draws the unwanted dark top rule.
        tabs_->tabBar()->setIconSize(QSize(19,19)); // one hollow crescent per PDF tab
        tabs_->tabBar()->setExpanding(false);
        tabs_->tabBar()->setUsesScrollButtons(true);
        tabs_->setAcceptDrops(true);
        tabs_->tabBar()->setAcceptDrops(true);
        auto* initial = createEditor();
        performanceEvent("native-shell-before-library", performanceNow());
        installLibraryShell(*this, *initial);
        // Each collapsed panel now owns its restore button within the left
        // dock's original splitter slot; PDF tabs have no left-corner rail.
        performanceEvent("native-shell-after-library", performanceNow());
        auto* frame = centralWidget();
        static_cast<QVBoxLayout*>(frame->layout())->addWidget(tabs_);
        unattachedTabs.release(); // The shell's central frame now owns the tabs.
        open_ = new QAction(QStringLiteral("PDF 열기…"), this); open_->setObjectName(QStringLiteral("LunaOpenDocuments"));
        open_->setShortcut(QKeySequence(QStringLiteral("Ctrl+O"))); addAction(open_);
        open_->setToolTip(QStringLiteral("여러 PDF를 탭으로 열기 (Ctrl+O)"));
        connect(open_, &QAction::triggered, this, [this] { chooseFiles(); });
        auto* addCorner = new QWidget(tabs_);
        auto* addRow = new QHBoxLayout(addCorner); addRow->setContentsMargins(0, 0, 4, 0);
        auto* plus = new QToolButton(addCorner); plus->setObjectName(QStringLiteral("LunaNewTab")); plus->setIcon(readerIcon(QStringLiteral("add")));
        plus->setAccessibleName(QStringLiteral("새 PDF 탭 열기")); plus->setToolTip(QStringLiteral("새 PDF 탭 열기")); plus->setFixedSize(43, 41);
        addRow->addWidget(plus); tabs_->setCornerWidget(addCorner, Qt::TopRightCorner);
        connect(plus, &QToolButton::clicked, open_, &QAction::trigger);
        quit_ = new QAction(QStringLiteral("끝내기"), this); quit_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q"))); addAction(quit_);
        connect(quit_, &QAction::triggered, this, [this] { trace("shell-quit-action"); close(); });
        for (const auto& route : {qMakePair("actionSave", "Ctrl+S"), qMakePair("actionSave_As", "Ctrl+Shift+S"),
            qMakePair("actionFind", "Ctrl+F"), qMakePair("actionPrint", "Ctrl+P")}) {
            auto* key = new QAction(this); key->setShortcut(QKeySequence(QString::fromLatin1(route.second))); addAction(key);
            connect(key, &QAction::triggered, this, [this, name = QString::fromLatin1(route.first)] {
                if (auto* e = current()) if (auto* action = e->findChild<QAction*>(name); action && action->isEnabled()) action->trigger();
            });
        }
        // Ctrl+W is reserved for closing only the active tab. Do not expose a
        // competing QAction shortcut: embedded PDF4QT windows can also register
        // document/window Close actions, and Qt may choose another shortcut.
        // Our application event filter intercepts ShortcutOverride + KeyPress.
        performanceEvent("native-shell-before-reader-bind", performanceNow());
        finishEditor(initial);
        performanceEvent("native-shell-after-reader-bind", performanceNow());
        updater_ = new UpdateController(*this);
        QTimer::singleShot(12000, updater_, [this] {
            if (updater_ && !closing_) updater_->check(false);
        });
        // Long-running lab sessions also re-check periodically. The
        // controller itself enforces a 24-hour interval after a valid result;
        // offline checks may retry without interrupting the PDF reader.
        auto* updatePoll = new QTimer(this);
        updatePoll->setInterval(60 * 60 * 1000);
        connect(updatePoll, &QTimer::timeout, this, [this] {
            if (updater_ && !closing_) updater_->check(false);
        });
        updatePoll->start();
        setLibraryDocumentRouter(*this, [this](const QString& path) { open(path, "library-open"); },
            [this](const QString& path) {
                auto* existing = find(path);
                if (existing && existing->editor != current()) { activate(existing->editor); return true; }
                return false;
            }, [this](Editor* editor, const QString&, const QString& destination) {
                auto* s = session(editor); if (!s) return false;
                auto claim = makeClaim(editor);
                if (claim->acquire(destination) != DocumentClaim::Result::Acquired) {
                    s->claim.reset(); s->identity.clear(); s->loading = false;
                    QMessageBox::warning(this, QStringLiteral("이동된 PDF 열기"), QStringLiteral("파일은 이동했지만 다른 LUNA 창에서 열고 있습니다. 해당 창에서 확인해 주세요."));
                    return false;
                }
                s->claim = std::move(claim); s->identity = DocumentClaim::identity(destination); s->loading = true;
                return true;
            });
        connect(tabs_, &QTabWidget::currentChanged, this, [this](int) { updateMoonTabStates(); activateCurrent(); });
        connect(tabs_->tabBar(), &QTabBar::tabMoved, this,
                [this](int, int) { updateMoonTabStates(); });
        connect(tabs_, &QTabWidget::tabCloseRequested, this, [this](int index) { closeTab(index); });
        setAcceptDrops(true); qApp->installEventFilter(this);
        connect(&poll_, &QTimer::timeout, this, [this] { synchronize(); }); poll_.start(100);
        activateCurrent();
    }
    Editor* current() const { return tabs_ ? qobject_cast<Editor*>(tabs_->currentWidget()) : nullptr; }
    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
#ifdef Q_OS_WIN
        const auto* msg = static_cast<MSG*>(message);
        const bool shell = msg->hwnd == reinterpret_cast<HWND>(effectiveWinId());
        if (msg->message == WM_QUIT || (shell && (msg->message == WM_CLOSE || msg->message == WM_DESTROY ||
            msg->message == WM_NCDESTROY || msg->message == WM_SYSCOMMAND || msg->message == WM_SHOWWINDOW)) ||
            ((msg->message == WM_KEYDOWN || msg->message == WM_KEYUP) && msg->wParam == 'W')) {
            setProperty("LunaNativeMessage", int(msg->message)); setProperty("LunaNativeCommand", int(msg->wParam));
            setProperty("LunaNativeRepeat", bool(msg->lParam & (1L << 30)));
            setProperty("LunaNativeControl", bool(GetKeyState(VK_CONTROL) & 0x8000));
            trace(shell ? "native-shell-message" : "native-input-or-quit-message");
        }
#else
        Q_UNUSED(message);
#endif
        return false;
    }
    Editor* open(const QString& path, const char* origin = "api-or-startup") {
        const qint64 openStart = performanceNow();
        PerformanceSpan openSpan("open-dispatch");
        setProperty("LunaOpenOrigin", QString::fromLatin1(origin));
        setProperty("LunaRequestedDocument", QString::fromLatin1(QCryptographicHash::hash(DocumentClaim::identity(path).toUtf8(), QCryptographicHash::Sha256).toHex().left(16)));
        trace("document-open-request", current());
        const QFileInfo file(path);
        if (!file.isFile() || file.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive)) {
            QMessageBox::warning(this, QStringLiteral("PDF 열기 실패"), QStringLiteral("읽을 수 있는 PDF 파일을 선택해 주세요.")); return nullptr;
        }
        if (auto* existing = find(path)) { trace("document-open-existing-tab", existing->editor); activate(existing->editor); return existing->editor; }
        performanceEvent("open-path-and-dedup", openStart);
        Editor* editor = nullptr;
        for (const auto& s : sessions_) if (!s->loading && s->identity.isEmpty() && !s->editor->getProgramController()->getDocument()) { editor = s->editor; break; }
        bool created = false;
        if (!editor) { editor = createEditor(); finishEditor(editor); created = true; }
        auto* s = session(editor); auto claim = makeClaim(editor);
        const auto claimStart = performanceNow();
        const auto acquired = claim->acquire(path);
        performanceEvent("file-claim", claimStart);
        if (acquired != DocumentClaim::Result::Acquired) {
            if (created) dispose(editor);
            if (acquired == DocumentClaim::Result::Error) QMessageBox::warning(this, QStringLiteral("PDF 열기 실패"), QStringLiteral("문서 사용권을 확보하지 못했습니다. 파일은 변경하지 않았습니다."));
            return nullptr;
        }
        editor->getProgramController()->getPdfWidget()->getDrawWidget()->getWidget()->setProperty("LunaOpenStart", openStart);
        s->identity = DocumentClaim::identity(path); s->claim = std::move(claim); s->loading = true;
        editor->setProperty("LunaLoadGeneration", editor->property("LunaLoadGeneration").toInt() + 1);
        editor->setProperty("LunaOpenOrigin", QString::fromLatin1(origin));
        trace("document-open-dispatched", editor);
        { QScopedValueRollback<bool> dispatch(s->dispatchingOpen, true);
          editor->getProgramController()->openDocument(file.absoluteFilePath()); }
        activate(editor); updateTitle(editor);
        return editor;
    }
    void trace(const char* event, Editor* editor = nullptr) {
        const QString path = qApp->property("LunaLifecycleTracePath").toString(); if (path.isEmpty()) return;
        setProperty("LunaTraceSequence", property("LunaTraceSequence").toInt() + 1);
        QJsonObject row{{"sequence", property("LunaTraceSequence").toInt()}, {"ctrlWKeys", property("LunaCtrlWKeys").toInt()}, {"keyTarget", property("LunaKeyTarget").toString()}, {"event", QString::fromLatin1(event)}, {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"visible", isVisible()}, {"closing", closing_}, {"tabs", tabs_ ? tabs_->count() : 0},
            {"documents", documentCount()}, {"creations", property("LunaEditorCreations").toInt()},
            {"quitOnLastWindowClosed", qApp->quitOnLastWindowClosed()},
            {"pid", qApp->applicationPid()}, {"nativeMessage", property("LunaNativeMessage").toInt()},
            {"nativeCommand", property("LunaNativeCommand").toInt()},
            {"activeEditor", current() ? current()->property("LunaEditorSerial").toInt() : 0},
            {"destroyedEditor", property("LunaLastDestroyedEditor").toInt()},
            {"openOrigin", property("LunaOpenOrigin").toString()}, {"requestedDocumentId", property("LunaRequestedDocument").toString()},
            {"minimized", isMinimized()}};
        int foreignBars = 0;
        for (const auto& s : sessions_) for (auto* bar : s->editor->findChildren<QToolBar*>())
            if (toolBarArea(bar) != Qt::NoToolBarArea) ++foreignBars;
        row["shellOwnsEditorToolbars"] = foreignBars;
        row["qtAutoRepeat"] = property("LunaAutoRepeat").toBool();
        row["nativePreviousKeyDown"] = property("LunaNativeRepeat").toBool();
        row["nativeControlDown"] = property("LunaNativeControl").toBool();
#ifdef Q_OS_WIN
        DWORD processCode = 0;
        row["nativeProcessActive"] = bool(GetExitCodeProcess(GetCurrentProcess(), &processCode)) && processCode == STILL_ACTIVE;
        row["nativeWindowVisible"] = bool(IsWindowVisible(reinterpret_cast<HWND>(effectiveWinId())));
#endif
        if (editor) { row["editor"] = editor->property("LunaEditorSerial").toInt(); row["editorIsWindow"] = editor->isWindow();
            row["editorQuitOnClose"] = editor->testAttribute(Qt::WA_QuitOnClose); row["document"] = bool(editor->getProgramController()->getDocument());
            row["loadGeneration"] = editor->property("LunaLoadGeneration").toInt();
            row["editorOpenOrigin"] = editor->property("LunaOpenOrigin").toString();
            row["editorVisible"] = editor->isVisible();
            if (auto* s = session(editor)) { row["loading"] = s->loading; row["documentId"] = QString::fromLatin1(QCryptographicHash::hash(s->identity.toUtf8(), QCryptographicHash::Sha256).toHex().left(16)); }
        }
        QFile file(path); if (file.open(QIODevice::WriteOnly | QIODevice::Append)) { file.write(QJsonDocument(row).toJson(QJsonDocument::Compact)); file.write("\n"); }
    }
    bool closeTab(int index) {
        if (QApplication::activeModalWidget()) return false;
        auto* editor = qobject_cast<Editor*>(tabs_->widget(index)); if (!editor) return false;
        trace("close-tab-request", editor);
        auto* owned = session(editor);
        if (!owned || owned->loading || (!editor->getProgramController()->getDocument() && owned->identity.isEmpty())) { trace("empty-or-loading-close-noop", editor); return false; }
        // Ctrl+W already targets the active editor. Rebinding its panels and
        // toolbar during the key press can restart pending reader activation.
        if (current() != editor) activate(editor);
        auto* controller = editor->getProgramController();
        if (!controller->canClose()) { trace("close-tab-controller-busy", editor); return false; }
        if (!controller->askForSaveDocumentBeforeClose()) { trace("close-tab-save-not-approved", editor); return false; }
        if (tabs_->count() == 1) {
            // Keep the already-owned Editor/model alive as the empty reader.
            for (auto* popup : editor->findChildren<QDialog*>()) if (popup->isVisible() && popup->windowFlags().testFlag(Qt::Popup)) popup->reject();
            controller->closeDocument(); owned->claim.reset(); owned->saveClaim.reset();
            owned->identity.clear(); owned->loading = false;
            editor->setProperty("LunaRememberedPath", QString());
            updateTitle(editor); trace("last-document-cleared", editor); return true;
        }
        dispose(editor); return true;
    }
    int documentCount() const { int count = 0; for (const auto& s : sessions_) if (!s->identity.isEmpty()) ++count; return count; }
private:
    Session* session(Editor* e) const { for (const auto& s : sessions_) if (s->editor == e) return s.get(); return nullptr; }
    Session* find(const QString& path) const {
        const QString id = DocumentClaim::identity(path);
        for (const auto& s : sessions_) {
            auto* c = s->editor->getProgramController();
            if ((!id.isEmpty() && s->identity == id) ||
                (!id.isEmpty() && (c->getDocument() || s->loading) && DocumentClaim::identity(c->getOriginalFileName()) == id)) return s.get();
        }
        return nullptr;
    }
    std::unique_ptr<DocumentClaim> makeClaim(Editor* e) {
        QPointer<Editor> guarded(e);
        return std::make_unique<DocumentClaim>([this, guarded] { if (guarded) activate(guarded); });
    }
    Editor* createEditor() {
        PerformanceSpan span("editor-create");
        auto* editor = new Editor(tabs_); editor->setWindowFlags(Qt::Widget);
        editor->setAcceptDrops(true);
        editor->getProgramController()->getPdfWidget()->getDrawWidget()->getWidget()->setAcceptDrops(true);
        const int serial = property("LunaEditorCreations").toInt() + 1; setProperty("LunaEditorCreations", serial); editor->setProperty("LunaEditorSerial", serial);
        connect(editor, &QObject::destroyed, this, [this, serial] { setProperty("LunaLastDestroyedEditor", serial); trace("editor-destroyed"); });
        editor->setAttribute(Qt::WA_DeleteOnClose, false); editor->setAttribute(Qt::WA_QuitOnClose, false); editor->installEventFilter(this);
        auto s = std::make_unique<Session>(); s->editor = editor; sessions_.push_back(std::move(s));
        tabs_->addTab(editor, luna::tabMoonIcon(tabs_->count()==0), QStringLiteral("PDF 열기"));
        const int index = tabs_->indexOf(editor);
        for (auto side : {QTabBar::LeftSide, QTabBar::RightSide}) if (auto* old = tabs_->tabBar()->tabButton(index, side)) {
            tabs_->tabBar()->setTabButton(index, side, nullptr); old->deleteLater();
        }
        auto* close = new QToolButton(tabs_->tabBar()); close->setObjectName(QStringLiteral("LunaCloseTab"));
        close->setAccessibleName(QStringLiteral("이 PDF 탭 닫기")); close->setIcon(readerIcon(QStringLiteral("tab-close"))); close->setIconSize(QSize(14, 14)); close->setFixedSize(18, 18); close->setToolTip(QStringLiteral("이 PDF 탭 닫기"));
        QPointer<Editor> guarded(editor); connect(close, &QToolButton::clicked, this, [this, guarded] { if (guarded) closeTab(tabs_->indexOf(guarded)); });
        tabs_->tabBar()->setTabButton(index, QTabBar::RightSide, close);
        updateMoonTabStates();
        trace("editor-created", editor); return editor;
    }
    void finishEditor(Editor* editor) {
        PerformanceSpan span("editor-ui-bind");
        performanceEvent("native-editor-before-reader-prepare", performanceNow());
        prepareReaderSession(*editor, *this);
        if (auto* view = editor->findChild<QMenu*>(QStringLiteral("menuView")))
            if (auto* zoom = findChild<QAction*>(QStringLiteral("LunaDefaultOpeningZoom")))
                if (!view->actions().contains(zoom)) view->addAction(zoom);
        performanceEvent("native-editor-after-reader-prepare", performanceNow());
        if (auto* bar = editor->findChild<QToolBar*>(QStringLiteral("mainToolBar"))) bar->hide();
        editor->statusBar()->hide();
        auto* controller = editor->getProgramController();
        for (const char* name : {"actionClose", "actionQuit"})
            if (auto* action = editor->findChild<QAction*>(QString::fromLatin1(name))) connect(action, &QAction::triggered, this, [this, editor, name] {
                trace(name, editor);
                // The existing native slot runs first. Only an accepted close
                // clears its document; synchronize the tab/claim afterwards.
                if (QByteArray(name) == "actionClose" && !editor->getProgramController()->getDocument()) closeTab(tabs_->indexOf(editor));
            });
        auto* original = editor->findChild<QAction*>(QStringLiteral("actionOpen"));
        if (original) {
            original->setShortcut({}); if (open_->icon().isNull()) open_->setIcon(original->icon());
            for (auto* menu : editor->findChildren<QMenu*>()) {
                if (menu->actions().contains(original)) { menu->insertAction(original, open_); menu->removeAction(original); }
            }
            if (auto* bar = editor->findChild<QToolBar*>(QStringLiteral("mainToolBar"))) { bar->insertAction(original, open_); bar->removeAction(original); }
        }
        if (auto* quit = editor->findChild<QAction*>(QStringLiteral("actionQuit"))) {
            quit->setShortcut({});
            for (auto* menu : editor->findChildren<QMenu*>()) if (menu->actions().contains(quit)) { menu->insertAction(quit, quit_); menu->removeAction(quit); }
        }
        connect(controller, &pdfviewer::PDFProgramController::lunaOpenRequested, this, [this, editor](const QString& path, bool* handled) {
            trace("controller-open-request", editor);
            auto* s = session(editor); if (!s) { *handled = true; return; }
            const QString identity = DocumentClaim::identity(path);
            if (s->dispatchingOpen) return;
            if (identity == s->identity && (editor->property("LunaMoveRestorePending").toBool() || !editor->getProgramController()->getDocument())) {
                s->loading = true; return;
            }
            *handled = true; open(path, "native-controller-request");
        }, Qt::DirectConnection);
        connect(controller, &pdfviewer::PDFProgramController::lunaDocumentLoadFinished, this, [this, editor](bool success) {
            trace(success ? "document-load-completed" : "document-load-failed", editor);
            auto* s = session(editor); if (!s || closing_) return;
            s->loading = false;
            if (!success) {
                s->claim.reset(); s->identity.clear();
                QTimer::singleShot(0, editor, [this, editor] {
                    auto* failed = session(editor);
                    if (!closing_ && failed && !failed->loading && failed->identity.isEmpty() && !editor->getProgramController()->getDocument() && tabs_->count() > 1) dispose(editor);
                });
            }
            updateTitle(editor);
        });
        for (const auto* name : {"actionSave", "actionSave_As", "actionFind", "actionPrint", "actionClose"})
            if (auto* action = editor->findChild<QAction*>(QString::fromLatin1(name))) action->setShortcut({});
        for (auto* action : editor->findChildren<QAction*>()) if (!action->shortcut().isEmpty()) {
            editor->addAction(action); action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            if (action->shortcuts().contains(QKeySequence("Ctrl+W")) || action->shortcuts().contains(QKeySequence("Ctrl+Q"))) {
                setProperty("LunaKeyTarget", action->objectName()); trace("competing-editor-close-shortcut", editor);
            }
        }
        connect(editor, &QWidget::windowTitleChanged, this, [this, editor] { QTimer::singleShot(0, editor, [this, editor] { updateTitle(editor); }); });
        connect(controller, &pdfviewer::PDFProgramController::lunaSavePathRequested, this, [this, editor](const QString& path, bool* allowed) {
            auto* s = session(editor); if (!s) { *allowed = false; return; }
            s->saveClaim.reset();
            const QString destination = DocumentClaim::identity(path);
            if (destination == s->identity) return;
            if (destination.isEmpty() || (find(path) && find(path) != s)) {
                *allowed = false;
                QMessageBox::warning(this, QStringLiteral("저장 경로 충돌"), QStringLiteral("다른 탭에서 열린 PDF 경로에는 덮어쓸 수 없습니다.")); return;
            }
            auto reservation = makeClaim(editor);
            if (reservation->acquire(path) != DocumentClaim::Result::Acquired) {
                *allowed = false; QMessageBox::warning(this, QStringLiteral("저장 경로 사용 중"), QStringLiteral("다른 LUNA 창에서 사용 중인 경로입니다.")); return;
            }
            s->saveClaim = std::move(reservation);
        }, Qt::DirectConnection);
        connect(controller, &pdfviewer::PDFProgramController::lunaSavePathFinished, this, [this, editor](const QString& path, bool success) {
            if (auto* s = session(editor)) {
                if (success) {
                    if (s->saveClaim) s->claim = std::move(s->saveClaim);
                    editor->setProperty("LunaPreserveReopenView", true);
                    s->identity = DocumentClaim::identity(path); updateTitle(editor);
                }
                s->saveClaim.reset();
            }
        }, Qt::DirectConnection);
    }
    void activate(Editor* editor) {
        if (!editor || closing_) return;
        if (auto* modal = QApplication::activeModalWidget()) { pendingActivation_ = editor; modal->raise(); modal->activateWindow(); return; }
        tabs_->setCurrentWidget(editor); if (isMinimized()) showNormal(); raise(); activateWindow(); activateCurrent(); }
    void activateCurrent() {
        PerformanceSpan span("active-editor-ui-bind");
        auto* editor = current(); if (!editor || closing_) return;
        for (const auto& s : sessions_) if (s->editor != editor)
            for (auto* popup : s->editor->findChildren<QDialog*>())
                if (popup->isVisible() && popup->windowFlags().testFlag(Qt::Popup)) popup->reject();
        bindLibraryEditor(*this, *editor);
        menuBar()->clear(); for (auto* action : editor->menuBar()->actions()) menuBar()->addAction(action);
        // An explicit user action registers LUNA as an eligible Windows .pdf
        // app without ever replacing the Windows UserChoice default.
        auto* associationAction=findChild<QAction*>(QStringLiteral("LunaRegisterPdfAssociation"));
        if(!associationAction) {
            associationAction=new QAction(QStringLiteral("PDF 기본 앱으로 설정…"),this);
            associationAction->setObjectName(QStringLiteral("LunaRegisterPdfAssociation"));
            connect(associationAction,&QAction::triggered,this,[this] {
                QString failure;
                const QString exe=QCoreApplication::applicationFilePath();
                if(!luna::PdfAssociation::registerCurrentUser(exe,&failure)) {
                    QMessageBox::warning(this,QStringLiteral("PDF 기본 앱 등록 실패"),failure);
                    return;
                }
                QMessageBox::information(this,QStringLiteral("LUNA PDF 파일 연결 등록"),
                    QStringLiteral("LUNA Library가 Windows의 PDF 기본 앱 후보로 등록됐습니다.\n\n"
                        "설정 → 앱 → 기본 앱에서 LUNA Library를 선택하고 .pdf를 지정해 주세요.\n"
                        "Windows 정책상 앱이 사용자의 기본 앱을 강제로 바꾸지는 않습니다.\n\n"
                        "LUNA 포터블 폴더를 이동했다면 여기서 다시 등록해야 합니다."));
                if(!QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:defaultapps"))))
                    QMessageBox::information(this,QStringLiteral("Windows 기본 앱"),
                        QStringLiteral("Windows 설정 → 앱 → 기본 앱을 직접 열어 주세요."));
            });
        }
        auto* associationMenu=editor->findChild<QMenu*>(QStringLiteral("menuFile"));
        if(!associationMenu)
            associationMenu=editor->findChild<QMenu*>(QStringLiteral("menuHelp"));
        if(associationMenu && !associationMenu->actions().contains(associationAction)) {
            associationMenu->addSeparator();
            associationMenu->addAction(associationAction);
        }
        if (auto* help = editor->findChild<QMenu*>(QStringLiteral("menuHelp"))) {
            // The LUNA shell owns the user-facing identity. Keep third-party
            // licenses accessible, but do not open the PDF engine's About,
            // sponsorship or upstream source screens as the app's own brand.
            for (const char* name : {"actionGetSource", "actionBecomeASponsor", "actionAbout"})
                if (auto* upstream = editor->findChild<QAction*>(QString::fromLatin1(name)))
                    help->removeAction(upstream);
            auto* about = findChild<QAction*>(QStringLiteral("LunaAboutApp"));
            if (!about) {
                about = new QAction(QStringLiteral("LUNA Library 정보…"), this);
                about->setObjectName(QStringLiteral("LunaAboutApp"));
                connect(about, &QAction::triggered, this, [this] {
                    QMessageBox::information(this, QStringLiteral("LUNA Library"),
                        QStringLiteral("LUNA Library\n\n"
                            "독립 실행형 Windows PDF 라이브러리 및 논문 관리 프로그램입니다.\n"
                            "LUNA 자체 인터페이스와 문서 관리 기능을 제공합니다.\n"
                            "PDF 처리에는 제3자 오픈소스 구성요소가 포함되어 있으며, "
                            "도움말의 오픈소스 라이선스에서 확인할 수 있습니다."));
                });
            }
            auto* notices = findChild<QAction*>(QStringLiteral("LunaOpenSourceLicenses"));
            if (!notices) {
                notices = new QAction(QStringLiteral("오픈소스 라이선스…"), this);
                notices->setObjectName(QStringLiteral("LunaOpenSourceLicenses"));
                connect(notices, &QAction::triggered, this, [this] {
                    const QDir app(QCoreApplication::applicationDirPath());
                    QFile notice(app.filePath(QStringLiteral("LUNA_LICENSE_NOTICE.md")));
                    QFile license(app.filePath(QStringLiteral("PDF4QT_LICENSE.txt")));
                    if (!notice.open(QIODevice::ReadOnly) || !license.open(QIODevice::ReadOnly)) {
                        QMessageBox::warning(this, QStringLiteral("오픈소스 라이선스"),
                            QStringLiteral("라이선스 고지 파일이 누락됐습니다. LUNA 전체 패키지를 다시 확인해 주세요."));
                        return;
                    }
                    QMessageBox dialog(QMessageBox::Information, QStringLiteral("오픈소스 라이선스"),
                        QStringLiteral("LUNA에서 사용한 제3자 구성요소의 저작권 및 라이선스 고지입니다."),
                        QMessageBox::Ok, this);
                    dialog.setDetailedText(QString::fromUtf8(notice.readAll()) +
                        QStringLiteral("\n\n----- Original license -----\n") +
                        QString::fromUtf8(license.readAll()));
                    dialog.exec();
                });
            }
            if (!help->actions().contains(about)) help->addAction(about);
            if (!help->actions().contains(notices)) help->addAction(notices);
            if (updater_ && !help->actions().contains(updater_->action()))
                help->addAction(updater_->action());
            if (updater_ && !help->actions().contains(updater_->automaticAction()))
                help->addAction(updater_->automaticAction());
        }
        bindCommonReaderToolbar(*this, *editor);
        editor->getProgramController()->getPdfWidget()->setFocus(); updateTitle(editor);
    }
    void updateMoonTabStates() {
        if(!tabs_)return;
        const int active=tabs_->currentIndex();
        for(int i=0;i<tabs_->count();++i) {
            const bool selected=i==active;
            tabs_->setTabIcon(i,luna::tabMoonIcon(selected));
            tabs_->tabBar()->setTabTextColor(i,
                selected?QColor(QStringLiteral("#193E71")):
                         QColor(QStringLiteral("#89929F")));
        }
    }
    void updateTitle(Editor* editor) {
        auto* s = session(editor); if (!s || closing_) return;
        auto* c = editor->getProgramController(); const QString path = c->getOriginalFileName();
        const QString display = (c->getDocument() || s->loading) && !path.isEmpty() ? path : s->identity;
        // The paper card and the reader tab share the same extracted title.
        // File paths remain the real disk path, never an invented title-based path.
        const QString id = s->identity; // Claim identity is cached; no 10 Hz filesystem canonicalization.
        if (!id.isEmpty() && !tabTitleCache_.contains(id)) {
            luna::Bibliography titles;
            tabTitleCache_.insert(id, titles.record(id).value(QStringLiteral("title")).toString().simplified());
        }
        const QString articleTitle = tabTitleCache_.value(id);
        QString text = display.isEmpty() ? QStringLiteral("PDF 열기") :
            (articleTitle.isEmpty() ? QFileInfo(display).fileName() : articleTitle);
        if (c->hasUnsavedChanges()) text += QStringLiteral(" *");
        if (s->loading && !c->getDocument()) text += QStringLiteral(" · 여는 중");
        const int index = tabs_->indexOf(editor); if (index >= 0) {
            // Keep tabs compact even when a single PDF has an extremely long filename.
            // The full filename remains available in the tooltip and window title.
            // Store the full title; the Qt tab bar elides it to its ACTUAL
            // current width as more papers open (Chrome-style compression).
            tabs_->setTabText(index, text);
            tabs_->setTabToolTip(index, articleTitle.isEmpty() ? display :
                articleTitle + QLatin1Char('\n') + display);
            for (auto side : {QTabBar::LeftSide, QTabBar::RightSide})
                if (auto* button = qobject_cast<QAbstractButton*>(tabs_->tabBar()->tabButton(index, side)))
                    button->setEnabled(!s->identity.isEmpty() && !s->loading && c->canClose() && editor->isEnabled());
        }
        if (editor == current()) setWindowTitle(QStringLiteral("LUNA Library") + (display.isEmpty() ? QString() : QStringLiteral(" · ") + text));
    }
    void synchronize() {
        const int revision = property("LunaBibliographyRevision").toInt();
        if (revision != lastBibliographyRevision_) {
            tabTitleCache_.clear();
            lastBibliographyRevision_ = revision;
        }
        if (pendingActivation_ && !QApplication::activeModalWidget()) {
            QPointer<Editor> next = pendingActivation_; pendingActivation_.clear(); if (session(next)) activate(next);
        }
        for (const auto& s : sessions_) {
            auto* c = s->editor->getProgramController();
            const bool present = bool(c->getDocument());
            if (present != s->observedDocument) {
                s->observedDocument = present;
                trace(present ? "observed-document-present" : "observed-document-absent", s->editor);
            }
            if (c->getDocument() && c->canClose() && s->editor->isEnabled()) recordLibraryDocument(*this, *s->editor);
            updateTitle(s->editor);
        }
    }
    void dispose(Editor* editor) {
        trace("editor-dispose", editor);
        // Rebind the one library before deleting its previous model/controller.
        if (current() == editor) for (const auto& s : sessions_) if (s->editor != editor) { activate(s->editor); break; }
        editor->getProgramController()->closeDocument(); editor->removeEventFilter(this);
        trace("disposed-document-closed", editor);
        tabs_->removeTab(tabs_->indexOf(editor));
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) if ((*it)->editor == editor) { sessions_.erase(it); break; }
        trace("editor-delete-deferred", editor); editor->deleteLater();
    }
    void chooseFiles() {
        const QString currentPath = current() ? current()->getProgramController()->getOriginalFileName() : QString();
        const QString start = currentPath.isEmpty() ? QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("LUNA"), QStringLiteral("LUNA Library")).value(QStringLiteral("library/root")).toString() : QFileInfo(currentPath).absolutePath();
        const auto paths = QFileDialog::getOpenFileNames(this, QStringLiteral("PDF 열기"), start, QStringLiteral("PDF (*.pdf *.PDF)"));
        for (const auto& path : paths) open(path, "file-dialog");
    }
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::KeyRelease && static_cast<QKeyEvent*>(event)->key() == Qt::Key_W) trace("ctrl-w-release", current());
        if (event->type() == QEvent::Show || event->type() == QEvent::Hide || event->type() == QEvent::WindowStateChange) {
            if (object == this) trace(event->type() == QEvent::Show ? "shell-show" : event->type() == QEvent::Hide ? "shell-hide" : "shell-window-state");
            else if (auto* editor = qobject_cast<Editor*>(object); editor && session(editor)) trace(event->type() == QEvent::Show ? "editor-show" : event->type() == QEvent::Hide ? "editor-hide" : "editor-window-state", editor);
        }
        if (event->type() == QEvent::Quit) {
            trace("application-quit-event");
            if (!closing_) { trace("unapproved-quit-blocked"); event->ignore(); return true; }
        }
        if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
            auto* target = qobject_cast<QWidget*>(object);
            auto* key = static_cast<QKeyEvent*>(event);
            bool ownedInput = target && (target == this || isAncestorOf(target));
            if (auto* nativeWindow = qobject_cast<QWindow*>(object)) {
                for (auto* ancestor = nativeWindow; ancestor; ancestor = ancestor->parent() ? ancestor->parent() : ancestor->transientParent())
                    if (ancestor == windowHandle()) { ownedInput = true; break; }
            }
            if (event->type() == QEvent::KeyPress && key->key() == Qt::Key_W && key->modifiers() == Qt::ControlModifier) {
                setProperty("LunaAutoRepeat", key->isAutoRepeat());
                setProperty("LunaKeyTarget", QString::fromLatin1(object->metaObject()->className())); trace("ctrl-w-arrival", current());
            }
            // Intercept Ctrl+W before native Editor shortcuts and ensure it is
            // never interpreted as a top-level window close.
            if (!closing_ && !QApplication::activeModalWidget() &&
                ownedInput &&
                key->key() == Qt::Key_W && key->modifiers() == Qt::ControlModifier) {
                if (event->type() == QEvent::KeyPress) { setProperty("LunaCtrlWKeys", property("LunaCtrlWKeys").toInt() + 1); trace("ctrl-w-key", current()); }
                key->accept();
                if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
                    closeTab(tabs_->currentIndex());
                return true;
            }
        }
        if (event->type() == QEvent::Close) if (auto* editor = qobject_cast<Editor*>(object)) {
            static_cast<QCloseEvent*>(event)->ignore(); QPointer<Editor> guarded(editor);
            QTimer::singleShot(0, this, [this, guarded] { if (guarded) closeTab(tabs_->indexOf(guarded)); }); return true;
        }
        if (event->type() == QEvent::DragEnter ||
            event->type() == QEvent::DragMove || event->type() == QEvent::Drop) {
            auto* widget = qobject_cast<QWidget*>(object);
            if (!widget || widget->window() != this) return false;
            // The folder tree owns file moves/copies. The global PDF opener
            // must never consume its DragEnter/DragMove/Drop events.
            for (auto* parent = widget; parent; parent = parent->parentWidget())
                if (parent->objectName() == QStringLiteral("LunaFolderDropTree") ||
                    parent->objectName() == QStringLiteral("LunaFolderDocumentsButton"))
                    return false;
            auto* drop = static_cast<QDropEvent*>(event);
            const auto urls = drop->mimeData()->urls();
            if (urls.isEmpty()) return false;
            for (const auto& url : urls) {
                if (!url.isLocalFile()) return false;
                const QFileInfo file(url.toLocalFile());
                if (!file.isFile() || file.isSymLink() ||
                    file.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) != 0)
                    return false;
            }
            if (event->type() == QEvent::Drop)
                for (const auto& url : urls) open(url.toLocalFile(), "drop");
            // Opening an external PDF never moves the source file.
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            return true;
        }
        return QMainWindow::eventFilter(object, event);
    }
    void closeEvent(QCloseEvent* event) override {
        trace("shell-close-event", current());
        if (QApplication::activeModalWidget()) { event->ignore(); return; }
        for (const auto& s : sessions_) {
            activate(s->editor); auto* c = s->editor->getProgramController();
            if (!c->canClose() || !c->askForSaveDocumentBeforeClose()) { trace("shell-close-denied", s->editor); event->ignore(); return; }
        }
        closing_ = true; setProperty("LunaClosing", true); poll_.stop();
        unbindCommonReaderToolbar(*this);
        qApp->removeEventFilter(this);
        setLibraryDocumentRouter(*this, {}, {}, {});
        for (const auto& s : sessions_) {
            s->editor->removeEventFilter(this);
            s->editor->getProgramController()->closeDocument();
            s->claim.reset(); s->saveClaim.reset();
        }
        flushLibraryTitleRenames(*this);
        // Children remain owned by the shell until app.exec returns. This keeps
        // the library's model alive throughout close callbacks and Qt shutdown.
        event->accept(); trace("shell-close-approved"); qApp->quit();
    }
    QTabWidget* tabs_ = nullptr;
    QAction* open_ = nullptr;
    QAction* quit_ = nullptr;
    UpdateController* updater_ = nullptr;
    QTimer poll_;
    QHash<QString, QString> tabTitleCache_;
    int lastBibliographyRevision_ = -1;
    bool closing_ = false;
    QPointer<Editor> pendingActivation_;
    std::vector<std::unique_ptr<Session>> sessions_;
};
#ifdef Q_OS_WIN
// CI-only integration scenario, always uses the Python driver's disposable PDFs.
static void integrationRequire(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
static bool integrationWait(const std::function<bool()>& predicate, int timeout = 12000) {
    QElapsedTimer clock; clock.start();
    do { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); if (predicate()) return true; QThread::msleep(10); } while (clock.elapsed() < timeout);
    return false;
}
static QByteArray integrationBytes(const QString& path) { QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
static bool integrationKey(WORD key, bool control = false) {
    INPUT input[4]{}; int count = 0;
    auto append = [&](WORD vk, bool release) { input[count].type = INPUT_KEYBOARD; input[count].ki.wVk = vk; input[count++].ki.dwFlags = release ? KEYEVENTF_KEYUP : 0; };
    if (control) append(VK_CONTROL, false); append(key, false); append(key, true); if (control) append(VK_CONTROL, true);
    return SendInput(count, input, sizeof(INPUT)) == UINT(count);
}
static bool integrationType(const QString& text) {
    for (QChar ch : text) { INPUT input[2]{}; for (auto& i : input) { i.type = INPUT_KEYBOARD; i.ki.wScan = ch.unicode(); i.ki.dwFlags = KEYEVENTF_UNICODE; } input[1].ki.dwFlags |= KEYEVENTF_KEYUP; if (SendInput(2, input, sizeof(INPUT)) != 2) return false; }
    return true;
}
static bool integrationMove(NativeTabs& host, QWidget* widget, QPoint point) {
    const QPoint local = widget->mapTo(&host, point); POINT physical{0, 0}; ClientToScreen(reinterpret_cast<HWND>(host.winId()), &physical);
    physical.x += qRound(local.x() * host.devicePixelRatioF()); physical.y += qRound(local.y() * host.devicePixelRatioF());
    return SetCursorPos(physical.x, physical.y);
}
static bool integrationClick(NativeTabs& host, QWidget* widget, QPoint point, bool right = false) {
    if (!integrationMove(host, widget, point)) return false;
    INPUT input[2]{}; input[0].type = input[1].type = INPUT_MOUSE;
    input[0].mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    input[1].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
    return SendInput(2, input, sizeof(INPUT)) == 2;
}
static bool integrationPanelClick(NativeTabs& host, QWidget* widget) {
    // Toggling reparents this button and relayouts the dock/tab corner. QAction
    // state changes before the Windows/Qt geometry has settled. Require a
    // stationary, visible target before ONE real click; never retry a missed
    // click or trigger the action directly to make this acceptance pass.
    QRect previous; QElapsedTimer stable; stable.start();
    const bool ready = integrationWait([&] {
        const QRect rect(widget->mapToGlobal(QPoint()), widget->size());
        if (rect != previous) { previous = rect; stable.restart(); }
        return widget->isVisible() && widget->isEnabled() && stable.elapsed() >= 150;
    });
    const QPoint local = widget->mapTo(&host, widget->rect().center());
    const bool hit = QApplication::widgetAt(widget->mapToGlobal(widget->rect().center())) == widget;
    auto records = host.property("LunaPanelClickDiagnostics").toJsonArray();
    records.append(QJsonObject{{"ready", ready}, {"x", local.x()}, {"y", local.y()},
        {"width", widget->width()}, {"height", widget->height()}, {"dpr", host.devicePixelRatioF()},
        {"qtHitIsButton", hit}});
    host.setProperty("LunaPanelClickDiagnostics", records);
    return ready && hit && integrationClick(host, widget, widget->rect().center());
}
static QWidget* integrationSurface(Editor* e) { return e->getProgramController()->getPdfWidget()->getDrawWidget()->getWidget(); }
static int integrationHighlights(Editor* e) {
    int count = 0; for (const auto& item : e->getProgramController()->getPdfWidget()->getAnnotationManager()->getPageAnnotations(0).annotations)
        if (item.annotation->getType() == pdf::AnnotationType::Highlight) ++count;
    return count;
}
static void integrationMouse(QWidget* widget, QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons held) {
    QMouseEvent event(type, QPointF(point), QPointF(widget->mapToGlobal(point)), button, held, Qt::NoModifier); QApplication::sendEvent(widget, &event);
}
static void integrationHighlight(NativeTabs& host, Editor* e, const QString& report) {
    auto* proxy = e->getProgramController()->getPdfWidget()->getDrawWidgetProxy(); const double zoom = proxy->getZoom(); proxy->zoom(1.0); proxy->goToPage(0);
    QPoint from, to; QRect selectionBounds;
    integrationRequire(integrationWait([&] {
        pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(0);
        const pdf::PDFTextLine* targetLine = nullptr;
        for (const auto& block : layout.getTextBlocks()) for (const auto& line : block.getLines()) {
            QString text; for (const auto& glyph : line.getCharacters()) text += glyph.character;
            if (text.contains(QStringLiteral("LUNA"))) targetLine = &line;
        }
        if (!targetLine) return false;
        const auto& chars = targetLine->getCharacters(); const auto view = proxy->getSnapshot(); const auto* page = view.getPageSnapshot(0);
        if (chars.size() < 8 || !page) return false;
        selectionBounds = page->pageToDeviceMatrix.mapRect(chars[0].boundingBox.boundingRect().united(chars[7].boundingBox.boundingRect())).toAlignedRect().adjusted(-4, -4, 4, 4);
        from = page->pageToDeviceMatrix.map(chars[0].boundingBox.boundingRect().center() - QPointF(1, 0)).toPoint();
        to = page->pageToDeviceMatrix.map(chars[7].boundingBox.boundingRect().center() + QPointF(1, -2)).toPoint();
        return integrationSurface(e)->rect().contains(from) && integrationSurface(e)->rect().contains(to);
    }), "Integrated highlight geometry unavailable");
    auto* drawSurface = integrationSurface(e);
    auto* select = e->findChild<QAction*>(QStringLiteral("actionSelectText"));
    integrationRequire(select && select->isEnabled(), "Text selection is unavailable");
    if (!select->isChecked()) select->trigger();
    auto* tools = e->getProgramController()->getToolManager();
    integrationRequire(select->isChecked() && tools->getActiveTool() == tools->getSelectTextTool(), "Native text-selection mode is not active before drag");
    const QImage beforeImage = drawSurface->grab().toImage();
    auto bluePixels = [&](const QImage& image, int* newDark = nullptr) {
        const qreal dpr = image.devicePixelRatio();
        const QRect physical(qFloor(selectionBounds.x() * dpr), qFloor(selectionBounds.y() * dpr),
            qCeil(selectionBounds.width() * dpr), qCeil(selectionBounds.height() * dpr));
        const QRect area = physical.intersected(image.rect()).intersected(beforeImage.rect()); int count = 0;
        if (newDark) *newDark = 0;
        for (int y = area.top(); y <= area.bottom(); ++y) for (int x = area.left(); x <= area.right(); ++x) {
            const QColor c = image.pixelColor(x, y), old = beforeImage.pixelColor(x, y);
            if (c.blue() - c.red() > 35 && c.blue() - c.green() > 15 && c.red() > 100) ++count;
            if (newDark && old.red() > 225 && old.green() > 225 && old.blue() > 225 && qGray(c.rgb()) < 80) ++*newDark;
        }
        return count;
    };
    drawSurface->setFocus(); integrationRequire(integrationMove(host, drawSurface, from), "Text drag cursor positioning failed");
    INPUT mouse{}; mouse.type = INPUT_MOUSE; mouse.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    integrationRequire(SendInput(1, &mouse, sizeof(INPUT)) == 1, "Text drag press failed");
    QCoreApplication::processEvents();
    for (int step = 1; step <= 8; ++step) {
        integrationRequire(integrationMove(host, drawSurface, from + (to - from) * step / 8), "Text drag motion failed");
        QCoreApplication::processEvents(); QThread::msleep(15);
    }
    const bool liveBlue = integrationWait([&] { return bluePixels(drawSurface->grab().toImage()) > 30; });
    mouse.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    integrationRequire(SendInput(1, &mouse, sizeof(INPUT)) == 1, "Text drag release failed");
    integrationRequire(liveBlue, "Dragging did not display translucent blue selection");
    auto* nativeSelection = e->getProgramController()->getToolManager()->getSelectTextTool();
    integrationRequire(integrationWait([&] { return nativeSelection->getSelectedText().contains(QStringLiteral("LUNA")); }), "Real mouse text selection failed");
    int newDark = 0;
    integrationRequire(bluePixels(drawSurface->grab().toImage(), &newDark) > 30 && newDark == 0, "Selection did not persist or added a dark outline");
    QApplication::clipboard()->clear();
    integrationRequire(integrationKey('C', true) && integrationWait([&] { return QApplication::clipboard()->text() == nativeSelection->getSelectedText(); }), "Real Ctrl+C did not copy selected text");
    integrationRequire(host.screen()->grabWindow(0).save(report + ".selection.png"), "Selection screenshot failed");
    auto* action = e->findChild<QAction*>(QStringLiteral("actionCreateTextHighlight")); integrationRequire(action && action->isEnabled(), "Integrated highlighter unavailable"); action->trigger();
    auto* draw = integrationSurface(e); const int before = integrationHighlights(e);
    integrationMouse(draw, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
    integrationMouse(draw, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    integrationMouse(draw, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    integrationMouse(draw, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    integrationRequire(integrationWait([&] { return integrationHighlights(e) == before + 1; }), "Integrated highlight was not created"); proxy->zoom(zoom);
}
static void integrationDirectory(QFileDialog* dialog, const QString& path) {
    dialog->setDirectory(path);
    if (auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) field->setText(QStringLiteral("."));
    QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
}
static QListWidget* integrationList(NativeTabs& host, const QString& path, QListWidgetItem** found) {
    auto* pages = host.findChild<QStackedWidget*>(QStringLiteral("LunaDocumentPages"));
    if (!pages) return nullptr;
    for (auto* list : pages->currentWidget()->findChildren<QListWidget*>()) for (int i = 0; i < list->count(); ++i)
        if (DocumentClaim::identity(list->item(i)->data(Qt::UserRole).toString()) == DocumentClaim::identity(path)) { *found = list->item(i); return list; }
    return nullptr;
}
static void integrationLayouts(NativeTabs& host, const QString& report) {
    const QSize oldSize = host.size(); const QPoint oldPosition = host.pos(); const auto flags = host.windowFlags();
    const bool quit = qApp->quitOnLastWindowClosed(); qApp->setQuitOnLastWindowClosed(false);
    QWidget capture; capture.setAttribute(Qt::WA_DontShowOnScreen); capture.resize(2400, 1600); capture.show();
    host.setParent(&capture, Qt::Widget); const double scale = host.devicePixelRatioF(); bool captured = true;
    for (const QSize pixels : {QSize(1366, 768), QSize(1920, 1080)}) {
        const QSize logical(qRound(pixels.width() / scale), qRound(pixels.height() / scale));
        host.resize(logical); host.show();
        const bool sizeMatches=integrationWait([&] { return host.size() == logical; });
        const bool imageSaved=sizeMatches &&
            host.grab().save(report + QStringLiteral(".%1.png").arg(pixels.width()));
        if (!sizeMatches || !imageSaved) {
            QJsonObject failedLayout{
                {"physicalWidth",pixels.width()}, {"physicalHeight",pixels.height()},
                {"qtScale",scale},
                {"targetLogicalWidth",logical.width()}, {"targetLogicalHeight",logical.height()},
                {"actualLogicalWidth",host.width()}, {"actualLogicalHeight",host.height()},
                {"minimumWidth",host.minimumWidth()}, {"minimumHeight",host.minimumHeight()},
                {"hintWidth",host.minimumSizeHint().width()},
                {"hintHeight",host.minimumSizeHint().height()},
                {"resizeAccepted",sizeMatches}, {"grabSaved",imageSaved}
            };
            QSaveFile failure(report + QStringLiteral(".layout-failure.json"));
            if (failure.open(QIODevice::WriteOnly)) {
                failure.write(QJsonDocument(failedLayout).toJson());
                failure.commit();
            }
            captured=false;break;
        }
        QJsonObject metrics{{"width", host.width()}, {"height", host.height()}, {"dpr", scale}};
        for (const auto* name : {"LunaMainMenuBar", "LunaBrandFrame", "LunaCommonReaderToolbar", "LunaNavigation", "LunaDocuments", "LunaContentStack", "LunaPdfTabs", "LunaPdfTabBar"}) {
            if (auto* widget = host.findChild<QWidget*>(QString::fromLatin1(name))) {
                const QPoint origin = widget->mapTo(&host, QPoint());
                metrics[QString::fromLatin1(name)] = QJsonObject{{"x", origin.x()}, {"y", origin.y()}, {"width", widget->width()}, {"height", widget->height()}};
            }
        }
        QJsonArray fonts;
        for (auto* label : host.findChildren<QLabel*>()) if (label->objectName() == QStringLiteral("LunaLibraryTitle") || label->objectName() == QStringLiteral("LunaBrand")) {
            fonts.append(QJsonObject{{"text", label->text()}, {"family", QFontInfo(label->font()).family()},
                {"pixelSize", label->font().pixelSize()}, {"weight", int(label->font().weight())}, {"letterSpacing", label->font().letterSpacing()}});
        }
        metrics["headingFonts"] = fonts;
        QSaveFile geometry(report + QStringLiteral(".%1.geometry.json").arg(pixels.width()));
        integrationRequire(geometry.open(QIODevice::WriteOnly) && geometry.write(QJsonDocument(metrics).toJson()) > 0 && geometry.commit(), "Native UI metrics were not saved");
    }
    host.setParent(nullptr, flags); host.resize(oldSize); host.move(oldPosition); host.show(); qApp->setQuitOnLastWindowClosed(quit);
    host.raise(); host.activateWindow(); SetForegroundWindow(reinterpret_cast<HWND>(host.winId()));
    if (host.current()) integrationSurface(host.current())->setFocus();
    integrationRequire(captured, "Production tab layout size or capture failed");
}
// The same checks run on ordinary empty/positional-file launches, without the
// integration scenario's focus mode, reparenting or test file-dialog setup.
static bool auditChrome(NativeTabs& host, QJsonObject& out) {
    auto* bar = host.findChild<QToolBar*>(QStringLiteral("LunaCommonReaderToolbar"));
    auto* brand = host.findChild<QWidget*>(QStringLiteral("LunaBrandFrame"));
    const QRect desktop = host.screen()->availableGeometry();
    bool ok = desktop.contains(host.frameGeometry()) && bar && brand && bar->isVisible() && bar->visibleRegion().boundingRect().contains(bar->rect().adjusted(1,1,-1,-1));
    QJsonArray buttons;
    if (bar) for (auto* action : bar->actions()) {
        if (action->isSeparator()) continue;
        auto* widget = bar->widgetForAction(action);
        const QRect bounds = widget ? QRect(widget->mapTo(&host, QPoint()), widget->size()) : QRect();
        const bool visible = widget && widget->isVisible() && widget->visibleRegion().boundingRect().contains(widget->rect().adjusted(1,1,-1,-1)) && host.rect().contains(bounds) && desktop.contains(QRect(widget->mapToGlobal(QPoint()), widget->size()));
        auto* hit = widget ? QApplication::widgetAt(widget->mapToGlobal(widget->rect().center())) : nullptr;
        const bool hitTarget = hit && (hit == widget || widget->isAncestorOf(hit));
        buttons.append(QJsonObject{{"action", action->objectName()}, {"visible", visible}, {"enabled", action->isEnabled()}, {"x", bounds.x()}, {"y", bounds.y()}, {"width", bounds.width()}, {"height", bounds.height()}});
        ok &= visible && hitTarget;
    }
    if (brand) for (auto* action : host.menuBar()->actions()) {
        const QRect rect = host.menuBar()->actionGeometry(action);
        if (!rect.isEmpty()) ok &= !rect.intersects(QRect(brand->mapTo(host.menuBar(), QPoint()), brand->size()));
    }
    // A successful build must not ship the recurrent tiny Open/Save toolbar
    // at the upper-left after reopening LUNA. The shell owns only the one
    // common reader bar; embedded PDF4QT mainToolBar widgets stay hidden.
    int unexpectedToolbars = 0;
    for (auto* toolbar : host.findChildren<QToolBar*>()) {
        if (toolbar == bar) continue;
        if ((toolbar->objectName() == QStringLiteral("mainToolBar") ||
             toolbar->objectName() == QStringLiteral("LunaLibraryToolbar")) &&
            toolbar->isVisible())
            ++unexpectedToolbars;
        if (toolbar->objectName() == QStringLiteral("mainToolBar") &&
            host.toolBarArea(toolbar) != Qt::NoToolBarArea)
            ++unexpectedToolbars;
    }
    out["unexpectedToolbars"] = unexpectedToolbars;
    ok &= unexpectedToolbars == 0;
    out["controls"] = buttons; out["accepted"] = ok;
    out["dpr"] = host.devicePixelRatioF();
    out["clientWidth"] = host.width(); out["clientHeight"] = host.height();
    out["desktopWidth"] = desktop.width(); out["desktopHeight"] = desktop.height();
    out["frameOnDesktop"] = desktop.contains(host.frameGeometry());
    const QImage chrome = host.grab().toImage();
    const qreal dpr = chrome.devicePixelRatio();
    QJsonArray panels;
    for (const char* name : {"LunaNavigation", "LunaDocuments"}) {
        auto* panel = host.findChild<QWidget*>(QString::fromLatin1(name));
        if (!panel || panel->isHidden()) continue;
        const QPoint edge = panel->mapTo(&host, QPoint(panel->width()-1, panel->height()/2));
        const QPoint pixel(qFloor((edge.x()+0.5)*dpr),qFloor((edge.y()+0.5)*dpr));
        const QColor border = chrome.rect().contains(pixel) ? chrome.pixelColor(pixel) : QColor();
        const QImage own = panel->grab().toImage();
        const QPoint ownPixel(qFloor((panel->width()-0.5)*dpr),
                              qFloor(panel->height()*0.5*dpr));
        const QColor ownBorder=own.pixelColor(ownPixel);
        // Fractional DPI blends a one-logical-pixel edge across device pixels.
        // Compare exact host pixels to Qt's reference at the SAME geometry/DPR,
        // rather than declaring a blended but correct border the wrong color.
        QWidget reference(&host);
        reference.setAttribute(Qt::WA_StyledBackground, true);
        reference.setAttribute(Qt::WA_TransparentForMouseEvents, true);
        reference.setStyleSheet(QStringLiteral("background:%1; border:0; border-right:1px solid #E0E4ED;")
            .arg(QString::fromLatin1(name)==QStringLiteral("LunaNavigation")
                ? QStringLiteral("#F7F8FC") : QStringLiteral("#FFFFFF")));
        reference.setGeometry(QRect(panel->mapTo(&host,QPoint()),panel->size()));
        reference.show(); reference.raise();
        const QImage expected = host.grab().toImage();
        reference.hide();
        // Compare fully covered physical cells. A partial INNER cell also
        // contains the adjacent child's scrollbar, absent from the reference.
        // If the thin edge covers no whole cell (e.g. 125%), compare its entire
        // fractional strip instead. No RGB tolerance or scale is discarded.
        int first=qCeil(edge.x()*dpr), last=qFloor((edge.x()+1)*dpr);
        if (first>=last) { first=qFloor(edge.x()*dpr); last=qCeil((edge.x()+1)*dpr); }
        bool edgeMatches = true;
        QJsonArray edgeSamples;
        for (int x=first; x<last; ++x) {
            const QPoint sample(x,pixel.y());
            edgeMatches &= chrome.rect().contains(sample) && expected.rect().contains(sample) &&
                chrome.pixelColor(sample)==expected.pixelColor(sample);
            edgeSamples.append(QJsonObject{{"x",x},{"actual",chrome.pixelColor(sample).name()},
                                           {"reference",expected.pixelColor(sample).name()}});
        }
        panels.append(QJsonObject{{"name",QString::fromLatin1(name)},
            {"x",edge.x()-panel->width()+1},{"width",panel->width()},
            {"rightEdge",border.name()},{"ownRightEdge",ownBorder.name()},
            {"referenceRightEdge",expected.pixelColor(pixel).name()},{"renderedEdgeMatchesReference",edgeMatches},
            {"edgeSamples",edgeSamples},
            {"styledBackground",panel->testAttribute(Qt::WA_StyledBackground)},
            {"visibleWidth",panel->visibleRegion().boundingRect().width()}});
        ok &= ownBorder == QColor(QStringLiteral("#E0E4ED")) && edgeMatches;
    }
    out["panelColors"] = panels;
    out["accepted"] = ok;
    return ok;
}
static void verifyIntegration(NativeTabs& host, const QStringList& files, const QString& report, bool restore) {
    QJsonObject result{{"accepted", false}, {"physicalMonitorDpi", "unverified"}, {"input", "Win32 tab clicks, memo typing and shortcuts; Qt crop/highlight and dialog fixtures"}};
    auto write = [&] { result["panelClickDiagnostics"] = host.property("LunaPanelClickDiagnostics").toJsonArray(); QSaveFile output(report); if (output.open(QIODevice::WriteOnly)) { output.write(QJsonDocument(result).toJson()); output.commit(); } };
    auto phase = [&](const char* text) {
        const QString name = QString::fromLatin1(text); result["phase"] = name; host.setProperty("LunaIntegrationPhase", name); write();
        QTimer::singleShot(1500, &host, [&host, report, name] {
            if (host.property("LunaIntegrationPhase").toString() == name && host.isVisible() && host.screen())
                host.screen()->grabWindow(0).save(report + ".pending.png");
        });
    };
    try {
        phase("load and persistent library");
        auto* tabs = host.findChild<QTabWidget*>(QStringLiteral("LunaPdfTabs")); auto* a = host.current();
        auto ready = [](Editor* e) { if (!e) return false; auto* c = e->getProgramController(); return c->getDocument() && c->canClose() && e->isEnabled() && !e->property("LunaRememberedPath").toString().isEmpty(); };
        // Reused in the late Ctrl+W stress phase after the initial UI test
        // block has exited. Keep its lifetime at the integration function scope.
        auto liveBSource = [&]() -> QString {
            if (QFileInfo(files[1]).isFile()) return files[1];
            const QString verifiedName = QDir(QFileInfo(files[1]).absolutePath()).filePath(
                QStringLiteral("LUNA synthetic bravo test.pdf"));
            return QFileInfo(verifiedName).isFile() ? verifiedName : files[1];
        };
        integrationRequire(tabs && a && integrationWait([&] { return ready(a); }), "Integrated A did not load");
        if (restore) {
            // The previous process deliberately exited in focus mode with
            // navigation folded and papers expanded. Inspect actual startup
            // widgets before any test changes their state.
            auto* savedDock = host.findChild<QDockWidget*>(QStringLiteral("LunaLibraryDock"));
            auto* savedNav = host.findChild<QWidget*>(QStringLiteral("LunaNavigation"));
            auto* savedDocs = host.findChild<QWidget*>(QStringLiteral("LunaDocuments"));
            auto* savedFocus = host.findChild<QAction*>(QStringLiteral("LunaFocusMode"));
            auto* savedNavAction = host.findChild<QAction*>(QStringLiteral("LunaToggleNavigation"));
            integrationRequire(savedDock && savedNav && savedDocs && savedFocus && savedNavAction &&
                savedFocus->isChecked() && savedDock->isHidden() &&
                savedNav->isHidden() && !savedDocs->isHidden() && !savedNavAction->isChecked(),
                "Last sidebar and focus layout did not survive process restart");
            savedFocus->setChecked(false);
            integrationRequire(integrationWait([&] {
                return !savedDock->isHidden() && savedNav->isHidden() && !savedDocs->isHidden();
            }), "Restarted focus mode did not preserve prior independent folds");
            savedNavAction->trigger();
            integrationRequire(integrationWait([&] { return !savedNav->isHidden(); }),
                "Restarted folded navigation could not reopen");
            result["freshProcessSidebarAndFocusLayout"] = true;
        }
        phase("custom reading toolbar and trailing search/print");
        auto* readerBar=host.findChild<QToolBar*>(QStringLiteral("LunaCommonReaderToolbar"));
        auto* markerMenu=host.findChild<QMenu*>(QStringLiteral("LunaPinnedMarkerMenu"));
        auto* addMarker=host.findChild<QToolButton*>(QStringLiteral("LunaAddToolbarMarker"));
        auto* searchRight=host.findChild<QToolButton*>(QStringLiteral("LunaRightSearch"));
        auto* printRight=host.findChild<QToolButton*>(QStringLiteral("LunaRightPrint"));
        auto* bookmarkRight=host.findChild<QToolButton*>(QStringLiteral("LunaReaderBookmarks"));
        auto* copyRight=host.findChild<QToolButton*>(QStringLiteral("LunaRightCopyCurrentPdf"));
        auto* unsavedDot=host.findChild<QLabel*>(QStringLiteral("LunaReaderUnsavedStatus"));
        integrationRequire(readerBar && markerMenu && addMarker && searchRight && printRight && unsavedDot,
            "Custom marker menu, saved indicator or right-side reader actions missing");
        integrationRequire(searchRight->defaultAction()==a->findChild<QAction*>(QStringLiteral("actionFind")) &&
            printRight->defaultAction()==a->findChild<QAction*>(QStringLiteral("actionPrint")) &&
            searchRight->mapTo(readerBar,QPoint()).x()<printRight->mapTo(readerBar,QPoint()).x() &&
            printRight->mapTo(readerBar,QPoint(printRight->width(),0)).x()<=readerBar->width() &&
            readerBar->actions().contains(a->findChild<QAction*>(QStringLiteral("actionUndo"))) &&
            readerBar->actions().contains(a->findChild<QAction*>(QStringLiteral("actionRedo"))),
            "Print/Search did not remain on the right or native undo/redo toolbar actions were lost");
        integrationRequire(bookmarkRight && copyRight, "Bookmark or current-PDF toolbar button missing");
        // This is the first loaded PDF, before any tab switch, panel toggle
        // or marker/menu click. Compare the actions to the row itself as well.
        for (auto* button : {bookmarkRight, copyRight, searchRight, printRight}) {
            const int center = button->mapTo(readerBar,button->rect().center()).y();
            integrationRequire(button->iconSize()==readerBar->iconSize() &&
                center==printRight->mapTo(readerBar,printRight->rect().center()).y() &&
                qAbs(center-readerBar->rect().center().y())<=1 &&
                !button->menu(), "First-open toolbar icons do not share the same vertical center");
        }
        if (auto* listMode=host.findChild<QToolButton*>(QStringLiteral("LunaListViewMode"));
                listMode && listMode->isVisible()) {
            for (const char* name : {"LunaCardViewMode", "LunaSaveOpenPdfToFolder", "LunaDocumentsCollapseButton"}) {
                auto* button=host.findChild<QToolButton*>(QString::fromLatin1(name));
                integrationRequire(button && button->mapTo(&host,button->rect().center()).y() ==
                    listMode->mapTo(&host,listMode->rect().center()).y(), "First-open paper-header icon is off center");
            }
        }
        auto* selectLeft=readerBar->widgetForAction(a->findChild<QAction*>(QStringLiteral("actionSelectText")));
        auto* noteLeft=readerBar->widgetForAction(a->findChild<QAction*>(QStringLiteral("LunaFreeTextBox")));
        integrationRequire(selectLeft && noteLeft, "Left reader icon spacing references are missing");
        const auto centerX=[&](QWidget* button) {
            return button->mapTo(readerBar,button->rect().center()).x();
        };
        const int leftPitch=centerX(noteLeft)-centerX(selectLeft);
        QToolButton* trailing[] = {bookmarkRight,copyRight,searchRight,printRight};
        integrationRequire(leftPitch >= 36 && leftPitch <= 56, "Unexpected left toolbar icon pitch");
        for (int i=1; i<4; ++i) {
            const int rightPitch=centerX(trailing[i])-centerX(trailing[i-1]);
            if (qAbs(rightPitch-leftPitch)>1)
                qWarning("Reader icon pitch: left=%d right=%d pair=%d buttonWidth=%d",
                         leftPitch,rightPitch,i,trailing[i]->width());
            integrationRequire(qAbs(rightPitch-leftPitch)<=1,
                "Right toolbar icons are not spaced like the left toolbar icons");
        }
        result["firstOpenToolbarIconCenters"] = true;
        auto* eighth=host.findChild<QAction*>(QStringLiteral("LunaPinnedMarkerChoice8"));
        integrationRequire(eighth && eighth->isCheckable(), "Eighth marker pin/unpin action missing");
        QSettings settings;
        const QVariant oldMarkers=settings.value(QStringLiteral("annotations/pinnedHighlightSwatches"));
        eighth->setChecked(true);
        integrationRequire(readerBar->actions().contains(
            a->findChild<QAction*>(QStringLiteral("LunaHighlightSwatch8"))),
            "Pinned eighth marker was not added to the active toolbar");
        eighth->setChecked(false);
        integrationRequire(!readerBar->actions().contains(
            a->findChild<QAction*>(QStringLiteral("LunaHighlightSwatch8"))),
            "Unpinned marker remained in the toolbar");
        if (oldMarkers.isValid())
            settings.setValue(QStringLiteral("annotations/pinnedHighlightSwatches"),oldMarkers);
        else
            settings.remove(QStringLiteral("annotations/pinnedHighlightSwatches"));
        result["readerToolbarPinnedColorsAndRightActions"]=true;
        // Use the native PDF4QT Properties dialog, and require the new LUNA
        // menu action to open directly on the Fonts tab with actual per-page
        // font resources. Synthetic fixture A has /F1 /Helvetica.
        phase("PDF native font inventory");
        auto* inventoryAction = a->findChild<QAction*>(QStringLiteral("LunaDocumentFontInventory"));
        auto* nativeProperties = a->findChild<QAction*>(QStringLiteral("actionProperties"));
        auto* fontFileMenu = a->findChild<QMenu*>(QStringLiteral("menuFile"));
        integrationRequire(inventoryAction && inventoryAction->isEnabled() &&
            nativeProperties && fontFileMenu &&
            fontFileMenu->actions().contains(inventoryAction) &&
            fontFileMenu->actions().indexOf(inventoryAction) <
                fontFileMenu->actions().indexOf(nativeProperties),
            "LUNA font inventory not reachable before native Properties");
        bool fontDialogOpened=false, fontTabSelected=false, fontDetailsCopied=false;
        int fontCount=-1;
        QTimer fontPoll;
        fontPoll.setInterval(35);
        QObject::connect(&fontPoll, &QTimer::timeout, &host, [&] {
            auto* dlg=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dlg || dlg->objectName()!=QStringLiteral("PDFDocumentPropertiesDialog")) return;
            fontDialogOpened=true;
            auto* fontTabs=dlg->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
            auto* fontTab=dlg->findChild<QWidget*>(QStringLiteral("fontsTab"));
            auto* fontTree=dlg->findChild<QTreeWidget*>(QStringLiteral("fontsTreeWidget"));
            fontTabSelected = fontTabs && fontTab && fontTabs->currentWidget()==fontTab &&
                fontTabs->tabText(fontTabs->indexOf(fontTab))==QStringLiteral("글꼴");
            if (fontTabSelected && fontTree && fontTree->topLevelItemCount()>0) {
                fontCount=fontTree->topLevelItemCount();
                auto* font = fontTree->topLevelItem(0);
                fontTree->setCurrentItem(font);
                if (auto* copy = fontTree->findChild<QAction*>(QStringLiteral("LunaCopyFontInformation"))) {
                    QApplication::clipboard()->clear();
                    copy->trigger();
                    const QString details = QApplication::clipboard()->text();
                    fontDetailsCopied = details.contains(font->text(0)) &&
                        details.contains(QStringLiteral("Embedded\tNo")) &&
                        details.contains(QStringLiteral("Subset\tNo")) &&
                        details.contains(QStringLiteral("Pages (font resources)\t1, 2"));
                }
                dlg->reject();
            }
        });
        QTimer fontGuard;
        fontGuard.setSingleShot(true);
        QObject::connect(&fontGuard, &QTimer::timeout, &host, [] {
            if (auto* dlg=qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                if (dlg->objectName()==QStringLiteral("PDFDocumentPropertiesDialog")) dlg->reject();
        });
        fontPoll.start(); fontGuard.start(4500);
        inventoryAction->trigger();
        fontGuard.stop(); fontPoll.stop();
        result["fontInventoryDiagnostics"]=QJsonObject{
            {"nativeDialogOpened",fontDialogOpened},
            {"fontsTabSelected",fontTabSelected},
            {"fontsFound",fontCount}, {"fontDetailsCopied",fontDetailsCopied}
        }; write();
        integrationRequire(fontDialogOpened && fontTabSelected && fontCount>=1,
            "LUNA font inventory did not display fonts from the native PDF");
        integrationRequire(fontDetailsCopied, "Font inventory could not copy embedding and resource pages");
        integrationRequire(ready(a), "Font inventory changed or closed the active PDF");
        phase("menu vertical alignment and library chrome");
        auto* menu = host.menuBar();
        integrationRequire(menu->height() == 48, "Menu/brand row differs from the approved HTML's 48 logical pixels");
        const QImage menuImage = menu->grab().toImage(); const qreal menuDpr = menuImage.devicePixelRatio(); QJsonArray centers;
        for (auto* action : menu->actions()) {
            if (!action->isVisible() || action->isSeparator()) continue;
            const QRect item = menu->actionGeometry(action);
            integrationRequire(qAbs(item.center().y() - menu->rect().center().y()) <= 1, "Menu hit rectangle is not vertically centered");
            const QRect pixels(QPoint(qRound(item.left() * menuDpr), qRound(item.top() * menuDpr)), QSize(qRound(item.width() * menuDpr), qRound(item.height() * menuDpr)));
            int inkTop = menuImage.height(), inkBottom = -1;
            for (int y = pixels.top(); y <= pixels.bottom() && y < menuImage.height(); ++y) for (int x = pixels.left(); x <= pixels.right() && x < menuImage.width(); ++x) {
                const QColor c = menuImage.pixelColor(x, y);
                if (c.red() < 100 && c.green() < 110 && c.blue() < 140) { inkTop = qMin(inkTop, y); inkBottom = qMax(inkBottom, y); }
            }
            integrationRequire(inkBottom >= inkTop && qAbs((inkTop + inkBottom) / (2.0 * menuDpr) - (menu->height() - 1) / 2.0) <= 3, "Painted menu glyphs are not vertically centered");
            centers.append(QJsonObject{{"menu", action->text()}, {"hitCenter", item.center().y()}, {"inkCenter", (inkTop + inkBottom) / (2.0 * menuDpr)}});
        }
        for (const char* name : {"LunaBrand", "LunaBrandIcon"}) {
            auto* brand = host.findChild<QWidget*>(QString::fromLatin1(name));
            integrationRequire(brand && qAbs(brand->mapTo(menu, brand->rect().center()).y() - menu->rect().center().y()) <= 1, "Brand icon/text is not vertically centered with menus");
        }
        auto* library = host.findChild<QWidget*>(QStringLiteral("LunaLibraryPanel")); integrationRequire(library, "Shared library missing");
        auto* paperTop = host.findChild<QWidget*>(QStringLiteral("LunaPaperHeader"));
        integrationRequire(paperTop && !tabs->tabBar()->drawBase() &&
            qAbs(paperTop->mapTo(&host, QPoint()).y() - tabs->tabBar()->mapTo(&host, QPoint()).y()) <= 8,
            "PDF tab top rule or paper/PDF header vertical alignment regressed");
        for (auto* widget : library->findChildren<QWidget*>()) integrationRequire(!widget->inherits("QProgressBar"), "Disk usage progress widget remains in the library");
        for (auto* label : library->findChildren<QLabel*>()) integrationRequire(!label->text().contains(QStringLiteral("디스크 사용 공간")) && !label->text().contains(QStringLiteral("저장 공간 정보 없음")), "Disk usage label remains in the library");
        result["menuGlyphAndBrandVerticalCenters"] = centers; result["diskUsageUiAbsent"] = true;
        integrationRequire(menu->grab().save(report + ".menu.png"), "Menu alignment capture failed");
        const QString memo = QStringLiteral("통합 메모 724");
        QListWidgetItem* paper = nullptr; QListWidget* list = nullptr;
        integrationRequire(integrationWait([&] { list = integrationList(host, files[0], &paper); return list && paper; }), "Actual library paper card missing");
        if (restore) {
            integrationRequire(paper->data(Qt::UserRole + 4).toString() == memo, "Paper memo did not survive process restart");
            integrationRequire(integrationHighlights(a) == 1, "Saved A highlight did not survive process restart");
            const QString thumb = luna::SidecarStorage::thumbnail(files[0], QStringLiteral(".png"));
            integrationRequire(QFileInfo::exists(thumb) && !QImage(thumb).isNull(), "Moved thumbnail missing after restart");
            result["freshProcessMemoPdfAndThumbnail"] = true;
        } else {
            integrationRequire(files.size() == 2, "Initial integrated fixture requires A and B");
            SetForegroundWindow(reinterpret_cast<HWND>(host.winId()));
            phase("folder selection");
            bool selectedFolder = false;
            QTimer directory; QObject::connect(&directory, &QTimer::timeout, &host, [&] {
                if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                    integrationDirectory(dialog, QFileInfo(files[0]).absolutePath()); selectedFolder = dialog->result() == QDialog::Accepted;
                }
            });
            directory.start(30); auto* location = host.findChild<QPushButton*>(QStringLiteral("LunaLocation")); integrationRequire(location, "Folder picker missing"); location->click(); directory.stop();
            integrationRequire(selectedFolder, "Native folder picker did not accept the library folder");
            phase("open B through public action");
            bool openedB = false; QTimer filePicker; QPointer<QFileDialog> openDialog;
            QObject::connect(&filePicker, &QTimer::timeout, &host, [&] { if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                if (openDialog != dialog) {
                    openDialog = dialog;
                    QTimer::singleShot(8000, dialog, [dialog] { if (dialog->isVisible()) dialog->reject(); });
                }
                dialog->setDirectory(QFileInfo(files[1]).absolutePath()); dialog->selectFile(files[1]);
                if (auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) field->setText(QFileInfo(files[1]).absoluteFilePath());
                const auto selected = dialog->selectedFiles();
                result["openDialogSelection"] = QJsonArray::fromStringList(selected);
                result["openDialogExpected"] = files[1];
                result["openDialogSelectedIdentity"] = DocumentClaim::identity(selected.value(0));
                result["openDialogExpectedIdentity"] = DocumentClaim::identity(files[1]); write();
                openedB = selected.size() == 1 && DocumentClaim::identity(selected.front()) == DocumentClaim::identity(files[1]);
                if (openedB) QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            }});
            filePicker.start(30); host.findChild<QAction*>(QStringLiteral("LunaOpenDocuments"))->trigger(); filePicker.stop();
            integrationRequire(openedB && integrationWait([&] { return host.documentCount() == 2 && host.current() != a && ready(host.current()); }), "Public open action did not create B tab");
            auto* b = host.current(); integrationRequire(host.open(files[1]) == b && host.documentCount() == 2, "Duplicate PDF opened another tab");
            // In v300 the verified first-page title physically renames B.pdf
            // while the integration fixture still retains its original path.
            // Resolve only the explicitly known synthetic article's new name,
            // and continue to inspect the real paper card + opened date.
            // Never weaken the date assertion or assume the old file survived.
            auto isolatedBibliography = [&] {
                if (!qEnvironmentVariableIsSet("LUNA_BIBLIOGRAPHY_TAB_FIXTURE")) return true;
                QJsonArray authorDiagnostics;
                bool independent=true;
                for (int index=0;index<2;++index) {
                    auto* editor=index==0?a:b;
                    const QString livePath=editor ?
                        editor->getProgramController()->getOriginalFileName() : QString();
                    QListWidgetItem* card=nullptr;
                    const bool filePresent=!livePath.isEmpty() && QFileInfo(livePath).isFile();
                    const bool cardPresent=filePresent && integrationList(host,livePath,&card) && card;
                    const QString expected=index==0 ? QStringLiteral("Final A. Writer") : QStringLiteral("Final B. Writer");
                    const QString actual=cardPresent ?
                        card->data(Qt::UserRole+5).toMap().value("authors").toString() : QString();
                    const bool correct=cardPresent && actual==expected &&
                        DocumentClaim::identity(card->data(Qt::UserRole).toString())==
                        DocumentClaim::identity(livePath);
                    authorDiagnostics.append(QJsonObject{
                        {"tabIndex",index},
                        {"syntheticFile",QFileInfo(livePath).fileName()},
                        {"filePresent",filePresent},
                        {"cardPresent",cardPresent},
                        {"author",actual},
                        {"expectedAuthor",expected},
                        {"correct",correct}
                    });
                    independent &= correct;
                }
                result["asyncAuthorDiagnostics"]=authorDiagnostics;
                return independent;
            };
            if (qEnvironmentVariableIsSet("LUNA_BIBLIOGRAPHY_TAB_FIXTURE")) {
                integrationRequire(a->getProgramController()->getDocument()->getInfo()->author == QStringLiteral("Hao Fang") &&
                    b->getProgramController()->getDocument()->getInfo()->author == QStringLiteral("Hao Fang"), "Wrong Info Author regression fixture was not loaded");
                integrationRequire(integrationWait(isolatedBibliography), "Asynchronous authors were missing or crossed document tabs");
                result["asyncBibliographyIsolatedAcrossTabs"] = true;
            }
            auto* pa = a->getProgramController()->getPdfWidget()->getDrawWidgetProxy(); auto* pb = b->getProgramController()->getPdfWidget()->getDrawWidgetProxy();
            integrationRequire(qAbs(pa->getZoom() - 2.0) < .001 && qAbs(pb->getZoom() - 2.0) < .001, "New integrated documents did not default to 200 percent");
            phase("common toolbar ownership, page and zoom input");
            auto* common = host.findChild<QToolBar*>(QStringLiteral("LunaCommonReaderToolbar"));
            auto* pageInput = host.findChild<QSpinBox*>(QStringLiteral("LunaCommonPage"));
            auto* zoomInput = host.findChild<QComboBox*>(QStringLiteral("LunaCommonZoom"));
            integrationRequire(common && common->parentWidget() == &host && common->height() == 51 && pageInput && zoomInput, "Common HTML toolbar missing or misplaced");
            auto* originalBar = b->findChild<QToolBar*>(QStringLiteral("mainToolBar"));
            integrationRequire(originalBar && originalBar->parentWidget() == b && !originalBar->isVisible() && host.toolBarArea(originalBar) == Qt::NoToolBarArea, "Native toolbar ownership moved into the shell layout");
            integrationRequire(common->actions().contains(b->findChild<QAction*>(QStringLiteral("actionSave"))) && !common->actions().contains(a->findChild<QAction*>(QStringLiteral("actionSave"))), "Common toolbar actions do not belong to the active Editor");
            integrationRequire(integrationClick(host, pageInput, pageInput->rect().center()) && integrationWait([&] { return pageInput->hasFocus(); }) && integrationKey('A', true) && integrationType(QStringLiteral("2")) && integrationKey(VK_RETURN), "Native common page input failed");
            const bool pageMoved = integrationWait([&] { const auto pages = b->getProgramController()->getPdfWidget()->getDrawWidget()->getCurrentPages(); return std::find(pages.begin(), pages.end(), 1) != pages.end(); });
            result["commonPageInputDiagnostics"] = QJsonObject{{"text", pageInput->text()}, {"value", pageInput->value()}, {"minimum", pageInput->minimum()}, {"maximum", pageInput->maximum()}, {"suffix", pageInput->suffix()}, {"focused", pageInput->hasFocus()}, {"nativeValue", b->findChild<QSpinBox*>(QStringLiteral("pageNumberSpinBox"))->value()}};
            integrationRequire(pageMoved, "Common page input did not use the native Editor");
            if (qEnvironmentVariableIntValue("LUNA_BOOKMARK_FIXTURE") == 1) {
                auto* menu = host.findChild<QMenu*>(QStringLiteral("LunaReaderBookmarksMenu"));
                auto* button = host.findChild<QToolButton*>(QStringLiteral("LunaReaderBookmarks"));
                integrationRequire(menu && button && button->isEnabled() && !button->icon().isNull(),
                    "Bookmarks tool button missing");
                auto refresh = [&] { integrationRequire(QMetaObject::invokeMethod(menu,"aboutToShow"),
                    "Could not refresh the real bookmark menu"); };
                auto find = [&](const char* name) { return menu->findChild<QAction*>(QString::fromLatin1(name),Qt::FindDirectChildrenOnly); };
                auto click = [&](const char* name) {
                    auto* entry = find(name);
                    integrationRequire(entry && entry->isEnabled(),"Bookmark action missing");
                    entry->trigger();
                };
                auto onPage = [&](int page) {
                    return integrationWait([&] {
                        const auto pages=b->getProgramController()->getPdfWidget()->getDrawWidget()->getCurrentPages();
                        return !pages.empty() && pages.front()==page;
                    });
                };
                pb->goToPage(1);
                integrationRequire(onPage(1),"Could not open bookmark fixture page two");
                refresh(); click("LunaBookmarkToggle"); refresh();
                integrationRequire(find("LunaBookmarkPage2") != nullptr,"Page two bookmark not saved");
                const int bIndex=tabs->currentIndex();
                tabs->setCurrentWidget(a);
                integrationRequire(integrationWait([&] { return host.current()==a; }),"Could not switch bookmark fixture tabs");
                refresh();
                integrationRequire(find("LunaBookmarkPage2")==nullptr,"Bookmark leaked into another PDF");
                tabs->setCurrentIndex(bIndex);
                integrationRequire(integrationWait([&] { return host.current()==b; }),"Could not return to bookmarked PDF");
                pb->goToPage(0);
                integrationRequire(onPage(0),"Could not move away from bookmark");
                refresh(); click("LunaBookmarkToggle"); refresh();
                integrationRequire(find("LunaBookmarkPage1") && find("LunaBookmarkPage2"),"Multiple bookmarks not retained");
                click("LunaBookmarkPage2");
                integrationRequire(onPage(1),"Bookmark jump did not reach page two");
                refresh(); click("LunaBookmarkToggle"); refresh();
                integrationRequire(!find("LunaBookmarkPage2") && find("LunaBookmarkPage1"),"Bookmark removal changed another page");
                click("LunaBookmarkPage1"); integrationRequire(onPage(0),"Bookmark jump did not reach page one");
                refresh(); click("LunaBookmarkToggle"); pb->goToPage(1);
                integrationRequire(onPage(1),"Could not restore fixture view after bookmark test");
                result["nativeBookmarksAcrossTabs"]=true;
            }
            auto* pageEdit = pageInput->findChild<QLineEdit*>();
            if (pageEdit) result["commonPageEditorGeometry"] = QJsonObject{{"visible", pageEdit->isVisible()}, {"x", pageEdit->x()}, {"y", pageEdit->y()}, {"width", pageEdit->width()}, {"height", pageEdit->height()}, {"text", pageEdit->text()}};
            integrationRequire(pageEdit && pageEdit->isVisible() && pageEdit->width() > 20 && pageEdit->height() > 10, "Common page text editor has no visible layout");
            pageInput->clearFocus(); QCoreApplication::processEvents();
            const QImage pageImage = pageInput->grab().toImage(); int pageInk = 0;
            const qreal pageDpr = pageImage.devicePixelRatio();
            for (int y = qRound(5 * pageDpr); y < pageImage.height() - qRound(5 * pageDpr); ++y)
                for (int x = qRound(8 * pageDpr); x < pageImage.width() - qRound(8 * pageDpr); ++x) {
                    const QColor pixel = pageImage.pixelColor(x, y);
                    if (pixel.red() < 120 && pixel.green() < 130 && pixel.blue() < 160) ++pageInk;
                }
            result["commonPageTextInkPixels"] = pageInk;
            pageImage.save(report + ".page-input.png");
            integrationRequire(pageInk >= 8, "Common page input text is not visibly painted");
            integrationRequire(integrationClick(host, zoomInput->lineEdit(), zoomInput->lineEdit()->rect().center()) && integrationWait([&] { return zoomInput->lineEdit()->hasFocus(); }) && integrationKey('A', true) && integrationType(QStringLiteral("150%")) && integrationKey(VK_RETURN), "Common zoom input focus or native typing failed");
            const bool zoomChanged = integrationWait([&] { return qAbs(pb->getZoom() - 1.5) < .001; });
            result["commonZoomInputDiagnostics"] = QJsonObject{{"text", zoomInput->currentText()}, {"focused", zoomInput->lineEdit()->hasFocus()}, {"nativeZoom", pb->getZoom()}};
            integrationRequire(zoomChanged, "Common zoom input did not update the active Editor");
            integrationRequire(qAbs(pa->getZoom() - 2.0) < .001, "Common toolbar changed an inactive document");
            // The native zoom input is still focused after the synthetic Enter.
            // Release the real editor focus and drain its editingFinished event
            // BEFORE seeding per-tab state through the draw proxy. A pending
            // 150% focus-out must never overwrite the next test's 135% B view.
            zoomInput->lineEdit()->clearFocus();
            QCoreApplication::processEvents();
            integrationRequire(qAbs(pb->getZoom() - 1.5) < .001 &&
                qAbs(pa->getZoom() - 2.0) < .001,
                "Common zoom focus-out changed another document");
            result["commonZoomFocusOutChecked"] = true;
            result["commonToolbarNativePageZoomAndActionOwnership"] = true;
            pa->zoom(1.25); pb->zoom(1.5);
            auto* focus = host.findChild<QAction*>(QStringLiteral("LunaFocusMode"));
            auto fitTabInput = [&] {
                focus->setChecked(true);
                const QSize available = host.screen()->availableGeometry().size();
                host.resize(qMin(760, available.width() - 24), available.height() - 48); host.move(8, 8);
                QCoreApplication::processEvents(); host.raise(); host.activateWindow();
                SetForegroundWindow(reinterpret_cast<HWND>(host.winId()));
            };
            phase("five compact tabs, scrolling and independent views");
            const QString directoryPath = QFileInfo(files[0]).absolutePath();
            const QStringList extraNames = QDir(directoryPath).entryList({QStringLiteral("UI-long-*.pdf")}, QDir::Files, QDir::Name);
            integrationRequire(extraNames.size() == 3, "Five-document fixture missing");
            QList<QPointer<Editor>> extra;
            for (const QString& name : extraNames) {
                QPointer<Editor> editor = host.open(QDir(directoryPath).filePath(name));
                integrationRequire(editor && integrationWait([&] { return ready(editor); }), "Extra PDF did not load"); extra.append(editor);
            }
            integrationRequire(host.documentCount() == 5, "Five PDFs are not simultaneously open");
            QList<QPointer<Editor>> documents{a, b}; documents.append(extra);
            // Title verification can physically rename a PDF after its tab
            // opens. Match each live reader's owned path, not the obsolete
            // fixture filename; wait for the asynchronous folder list refresh
            // without relaxing any of the five opened-date requirements.
            auto checkFiveOpenedDates = [&]() {
                QJsonArray diagnostics;
                QSet<QString> seenIdentities;
                bool allPresent=true;
                for (int index=0;index<documents.size();++index) {
                    auto* editor=documents[index].data();
                    const QString actualPath=editor ?
                        editor->getProgramController()->getOriginalFileName() : QString();
                    const QString identity=DocumentClaim::identity(actualPath);
                    const bool filePresent=!actualPath.isEmpty() && QFileInfo(actualPath).isFile();
                    QListWidgetItem* card=nullptr;
                    const auto* dateList=filePresent ? integrationList(host,actualPath,&card) : nullptr;
                    const bool cardPresent=dateList && card;
                    const QString date=cardPresent ? card->data(Qt::UserRole+3).toString() : QString();
                    const bool identityMatches=cardPresent &&
                        DocumentClaim::identity(card->data(Qt::UserRole).toString())==identity;
                    const bool unique=!identity.isEmpty() && !seenIdentities.contains(identity);
                    seenIdentities.insert(identity);
                    diagnostics.append(QJsonObject{
                        {"tabIndex",index},
                        {"syntheticFile",QFileInfo(actualPath).fileName()},
                        {"filePresent",filePresent},
                        {"cardPresent",cardPresent},
                        {"datePresent",!date.isEmpty()},
                        {"cardIdentityMatches",identityMatches},
                        {"uniqueIdentity",unique}
                    });
                    allPresent &= filePresent && cardPresent && !date.isEmpty() &&
                        identityMatches && unique;
                }
                result["openedDateDiagnostics"]=diagnostics;
                if (auto* pages=host.findChild<QStackedWidget*>(QStringLiteral("LunaDocumentPages"))) {
                    result["openedDatePageIndex"]=pages->currentIndex();
                    QJsonArray counts;
                    for (int i=0;i<pages->count();++i) {
                        int count=0;
                        for (auto* list:pages->widget(i)->findChildren<QListWidget*>())
                            count+=list->count();
                        counts.append(count);
                    }
                    result["openedDatePageRowCounts"]=counts;
                }
                return allPresent && seenIdentities.size()==5;
            };
            const bool fiveDatesStable=integrationWait(checkFiveOpenedDates,5000);
            write();
            integrationRequire(fiveDatesStable, "Opened date disappeared across Windows path spellings");
            fitTabInput(); // Keep real OS input inside the hosted runner's 1024px desktop, including at 150%.
            QList<int> scrollPositions; QList<double> zoomValues;
            QJsonArray seedViewportEvidence;
            for (int i = 0; i < documents.size(); ++i) {
                auto* editor = documents[i].data(); tabs->setCurrentWidget(editor);
                integrationRequire(integrationWait([&] { return ready(editor) &&
                    !editor->property("LunaMoveRestorePending").toBool(); }, 10000),
                    "Reader was not settled before five-tab zoom seed");
                const double zoom = 1.25 + i * .1;
                auto* widget = editor->getProgramController()->getPdfWidget();
                widget->getDrawWidgetProxy()->zoom(zoom);
                // Capture a REAL settled page viewport. Qt/PDF4QT may install
                // the page layout a few events after changing tabs or changing
                // zoom, temporarily exposing a 0..0 scrollbar. Capturing that
                // transient value and later insisting on it is not a valid
                // "restore reading position" assertion. Do not weaken the
                // subsequent exact zoom/scroll checks.
                int stableTicks = 0;
                const bool settledZoom = integrationWait([&] {
                    auto* proxy=widget->getDrawWidgetProxy();
                    const bool same = qAbs(proxy->getZoom()-zoom)<.001;
                    stableTicks = same ? stableTicks+1 : 0;
                    return stableTicks>=8 && !editor->property("LunaMoveRestorePending").toBool();
                }, 3500);
                auto* scroll = widget->getVerticalScrollbar();
                if (settledZoom) {
                    scroll->setValue(scroll->maximum() / 3);
                    QCoreApplication::processEvents();
                }
                seedViewportEvidence.append(QJsonObject{
                    {"tabIndex", i}, {"requestedZoom", zoom},
                    {"settledZoom", settledZoom},
                    {"actualZoom", widget->getDrawWidgetProxy()->getZoom()},
                    {"scrollPosition", scroll->value()},
                    {"scrollMax", scroll->maximum()},
                    {"renamePending", editor->property("LunaMoveRestorePending").toBool()}
                });
                result["fiveTabSeedDiagnostics"] = seedViewportEvidence; write();
                integrationRequire(settledZoom, "Five-tab zoom seed overwritten before title rename");
                integrationRequire(qAbs(widget->getDrawWidgetProxy()->getZoom()-zoom)<.001,
                    "Five-tab zoom seed changed during page layout reflow");
                scrollPositions.append(scroll->value()); zoomValues.append(zoom);
                const QRect tab = tabs->tabBar()->tabRect(tabs->indexOf(editor));
                integrationRequire(tab.width() >= 88 && tab.width() <= 240 && tab.height() == 41, "Responsive tabs exceeded compact size bounds");
            }
            // An extracted title may initiate an asynchronous close/move/reopen
            // while the five real PDF tabs are in use. Exercise that transition
            // with nonzero scroll positions, then require the rebind to finish;
            // never mistake PDF4QT's temporary 0..1 loading scrollbar for a
            // persistent independent-document view regression.
            flushLibraryTitleRenames(host);
            QJsonArray renameViewportEvidence;
            for (int i=0; i<documents.size(); ++i) {
                auto* editor=documents[i].data();
                tabs->setCurrentWidget(editor); QCoreApplication::processEvents();
                const bool settled=integrationWait([&] {
                    return ready(editor) && !editor->property("LunaMoveRestorePending").toBool();
                }, 10000);
                auto* view=editor->getProgramController()->getPdfWidget();
                auto* vertical=view->getVerticalScrollbar();
                const int available=vertical->maximum();
                const int expected=qMin(scrollPositions[i],available);
                const int observed=vertical->value();
                const double actualZoom=view->getDrawWidgetProxy()->getZoom();
                renameViewportEvidence.append(QJsonObject{
                    {"tabIndex",i}, {"rebindSettled",settled},
                    {"priorScroll",scrollPositions[i]}, {"scrollMax",available},
                    {"expectedWithinViewport",expected}, {"actualScroll",observed},
                    {"expectedZoom",zoomValues[i]}, {"actualZoom",actualZoom},
                    {"renamePending",editor->property("LunaMoveRestorePending").toBool()},
                    {"documentPresent",bool(editor->getProgramController()->getDocument())}
                });
                result["fiveTabRenameViewportDiagnostics"]=renameViewportEvidence; write();
                integrationRequire(settled, "Automatic title rename did not restore its original reader tab");
                integrationRequire(observed==expected && qAbs(actualZoom-zoomValues[i])<.001,
                    "Automatic title rename lost a reachable PDF reading position or zoom");
                // Re-seed after native reflow. A page that entirely fits its
                // new DPI viewport legitimately has no nonzero scroll value;
                // all subsequent 10x5 independent-tab comparisons stay exact.
                vertical->setValue(available/3);
                scrollPositions[i]=vertical->value();
            }
            for (int turn = 0; turn < 10; ++turn) for (int i = 0; i < documents.size(); ++i) {
                tabs->setCurrentWidget(documents[i]); QCoreApplication::processEvents();
                auto* editor=documents[i].data();
                integrationRequire(integrationWait([&] {
                    return ready(editor) && !editor->property("LunaMoveRestorePending").toBool();
                }, 10000), "Automatic title rename did not restore its original reader tab");
                auto* controller=editor->getProgramController();
                auto* widget=controller->getPdfWidget();
                const double actualZoom=widget->getDrawWidgetProxy()->getZoom();
                const int actualScroll=widget->getVerticalScrollbar()->value();
                const bool zoomPreserved=qAbs(actualZoom-zoomValues[i])<.001;
                const bool scrollPreserved=actualScroll==scrollPositions[i];
                if (!zoomPreserved || !scrollPreserved) {
                    result["fiveTabPositionDiagnostics"]=QJsonObject{
                        {"round",turn}, {"tabIndex",i},
                        {"expectedZoom",zoomValues[i]}, {"actualZoom",actualZoom},
                        {"expectedScroll",scrollPositions[i]}, {"actualScroll",actualScroll},
                        {"scrollMax",widget->getVerticalScrollbar()->maximum()},
                        {"busy",controller->getIsBusy()},
                        {"hasDocument",bool(controller->getDocument())},
                        {"renamePending",editor->property("LunaMoveRestorePending").toBool()},
                        {"sourceFileExists",QFileInfo(controller->getOriginalFileName()).isFile()}
                    };
                    write();
                }
                integrationRequire(zoomPreserved && scrollPreserved,
                    "Five-tab switch changed independent position or zoom");
            }
            integrationRequire(integrationWait(isolatedBibliography,5000), "Repeated tab switches changed another paper's author");
            auto* tabBar = tabs->tabBar();
            integrationRequire(tabBar->usesScrollButtons() && tabBar->elideMode() == Qt::ElideMiddle &&
                tabBar->iconSize() == QSize(19,19), "Tab scroll/elision mode changed");
            // Real Qt GUI: the selected tab must carry a distinctly BLUE
            // hollow moon; another tab has the soft grey version. Switching
            // tabs must update both icons and text shades, not the app icon.
            const int activeMoon=tabs->currentIndex();
            const int inactiveMoon=activeMoon==0?1:0;
            integrationRequire(activeMoon>=0 && inactiveMoon<tabs->count() &&
                !tabs->tabIcon(activeMoon).isNull() && !tabs->tabIcon(inactiveMoon).isNull() &&
                tabBar->tabTextColor(activeMoon)==QColor(QStringLiteral("#193E71")) &&
                tabBar->tabTextColor(inactiveMoon)==QColor(QStringLiteral("#89929F")) &&
                tabs->tabIcon(activeMoon).pixmap(48,48).toImage()!=
                    tabs->tabIcon(inactiveMoon).pixmap(48,48).toImage(),
                "Blue active / grey inactive outline-moon tabs did not render");
            tabs->setCurrentIndex(inactiveMoon); QCoreApplication::processEvents();
            integrationRequire(tabBar->tabTextColor(inactiveMoon)==QColor(QStringLiteral("#193E71")) &&
                tabBar->tabTextColor(activeMoon)==QColor(QStringLiteral("#89929F")),
                "Moon tab color did not follow actual active document");
            tabs->setCurrentIndex(activeMoon); QCoreApplication::processEvents();
            integrationRequire(tabBar->tabRect(4).width() >= 88 &&
                tabBar->tabRect(4).width() <= 192 &&
                !tabs->tabText(4).isEmpty() && !tabs->tabToolTip(4).isEmpty(),
                "Responsive tab title sizing or full tooltip missing");
            QToolTip::hideText();
            integrationRequire(integrationMove(host, tabBar, tabBar->tabRect(4).center()) && integrationWait([&] { return QToolTip::isVisible() && QToolTip::text() == tabs->tabToolTip(4); }), "Actual tab hover did not show full filename tooltip");
            QToolTip::hideText();
            integrationRequire(host.screen()->grabWindow(0).save(report + ".five-tabs.png"), "Five-tab desktop capture failed");
            focus->setChecked(false); integrationLayouts(host, report + ".five-tabs"); fitTabInput();
            tabs->setCurrentWidget(extra[0]); integrationSurface(extra[0])->setFocus();
            integrationRequire(integrationKey('W', true) && integrationWait([&] { return host.isVisible() && host.documentCount() == 4 && (!extra[0] || tabs->indexOf(extra[0]) == -1); }), "Ctrl+W did not close only the middle of five tabs");
            tabs->setCurrentWidget(extra[1]);
            QWidget* closeButton = tabBar->tabButton(tabs->indexOf(extra[1]), QTabBar::RightSide);
            if (!closeButton) closeButton = tabBar->tabButton(tabs->indexOf(extra[1]), QTabBar::LeftSide);
            integrationRequire(closeButton && integrationPanelClick(host, closeButton) && integrationWait([&] { return host.isVisible() && host.documentCount() == 3 && (!extra[1] || tabs->indexOf(extra[1]) == -1); }), "Tab X closed the wrong document or window");
            integrationRequire(extra[2] && host.closeTab(tabs->indexOf(extra[2])) && host.documentCount() == 2, "Extra-tab cleanup damaged original documents");
            tabs->setCurrentWidget(a); pa->zoom(1.25); pb->zoom(1.5);
            result["fiveTabsBoundedElidedTooltipScrollAndIndependentViews"] = true;
            phase("ten real independent library/paper panel toggle cycles");
            focus->setChecked(false);
            auto* navigationToggle = host.findChild<QToolButton*>(QStringLiteral("LunaNavigationCollapseButton"));
            auto* documentsToggle = host.findChild<QToolButton*>(QStringLiteral("LunaDocumentsCollapseButton"));
            auto* navRestore = host.findChild<QToolButton*>(QStringLiteral("LunaNavigationRestoreButton"));
            auto* docsRestore = host.findChild<QToolButton*>(QStringLiteral("LunaDocumentsRestoreButton"));
            auto* navigationPanel = host.findChild<QWidget*>(QStringLiteral("LunaNavigation"));
            auto* documentsPanel = host.findChild<QWidget*>(QStringLiteral("LunaDocuments"));
            auto* libraryDock = host.findChild<QDockWidget*>(QStringLiteral("LunaLibraryDock"));
            auto* navHeader = host.findChild<QWidget*>(QStringLiteral("LunaLibraryHeader"));
            auto* paperHeader = host.findChild<QWidget*>(QStringLiteral("LunaPaperHeader"));
            auto* navSlot = host.findChild<QWidget*>(QStringLiteral("LunaNavigationSlot"));
            auto* docsSlot = host.findChild<QWidget*>(QStringLiteral("LunaDocumentsSlot"));
            auto* navFold = host.findChild<QWidget*>(QStringLiteral("LunaNavigationFold"));
            auto* docsFold = host.findChild<QWidget*>(QStringLiteral("LunaDocumentsFold"));
            integrationRequire(navigationToggle && documentsToggle && navRestore && docsRestore &&
                               navigationPanel && documentsPanel && libraryDock && navHeader &&
                               paperHeader && navSlot && docsSlot && navFold && docsFold,
                               "Original panel slots or inline folded restore buttons missing");
            integrationRequire(navigationToggle->parentWidget() == navHeader &&
                               documentsToggle->parentWidget() == paperHeader &&
                               navRestore->parentWidget() == navFold && docsRestore->parentWidget() == docsFold &&
                               navFold->parentWidget() == navSlot && docsFold->parentWidget() == docsSlot &&
                               !navigationToggle->icon().isNull() && !documentsToggle->icon().isNull() &&
                               !host.findChild<QWidget*>(QStringLiteral("LunaTabCorner")),
                               "Panel controls floated away from their original slots");
            auto buttonsVisible = [&] {
                return (navigationPanel->isHidden() ? navRestore->isVisible() : navigationToggle->isVisible()) &&
                       (documentsPanel->isHidden() ? docsRestore->isVisible() : documentsToggle->isVisible()) &&
                       (navFold->isVisible() == navigationPanel->isHidden()) &&
                       (docsFold->isVisible() == documentsPanel->isHidden()) &&
                       navSlot->x() < docsSlot->x();
            };
            integrationRequire(buttonsVisible() && !navigationPanel->isHidden() &&
                               !documentsPanel->isHidden() && libraryDock->isVisible(),
                               "Initial pane header geometry invalid");
            // The preceding five-tab snapshots restore a compact 660px
            // shell. Expand the whole application BEFORE requesting a 690px
            // sidebar: a dock cannot exceed its enclosing window width.
            host.resize(host.screen()->availableGeometry().size() - QSize(48, 80));
            host.move(16, 16);
            QCoreApplication::processEvents();
            host.resizeDocks({libraryDock}, {690}, Qt::Horizontal);
            result["manualDockWidthDiagnostics"] = QJsonObject{
                {"requestedWidth", 690}, {"windowWidth", host.width()},
                {"dockWidth", libraryDock->width()}, {"dockMax", libraryDock->maximumWidth()},
                {"availableWidth", host.screen()->availableGeometry().width()}};
            // Wait for the actual requested geometry, not the first interim
            // width above 620px. Qt's asynchronous dock-layout negotiation can
            // briefly cross 620px while heading to 690px. The earlier test
            // sampled that transient width, then compared against the correctly
            // persisted, settled 690px value (confirmed in CI's INI artifact).
            // A dock width can pass through 686..689 on the way to 690.
            // Never snapshot the first in-range interim size and then compare
            // that stale sample with the final, correctly persisted 690px INI.
            // Observe actual geometry and on-disk persistence *together* while
            // processing real native events; insist they agree at the same time.
            integrationRequire(integrationWait([&] {
                const int actual = libraryDock->width();
                const int saved = QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                    QStringLiteral("LUNA"), QStringLiteral("LUNA Library"))
                    .value(QStringLiteral("library/expandedDockWidth")).toInt();
                return qAbs(actual - 690) <= 4 && saved == actual;
            }), "Expanded dock width was not persisted after manual resize");
            const int userDockWidth = libraryDock->width();
            auto* panelSplitter = host.findChild<QSplitter*>(QStringLiteral("LunaLibrarySplitter"));
            integrationRequire(panelSplitter, "Panel splitter missing");
            panelSplitter->setSizes({280, userDockWidth - 292});
            QCoreApplication::processEvents();
            panelSplitter->splitterMoved(panelSplitter->sizes().first(), 1);
            const int userNavigationWidth = navSlot->width();
            const int userDocumentsWidth = docsSlot->width();
            result["settledDockWidthDiagnostics"] = QJsonObject{
                {"requestedWidth", 690}, {"settledDockWidth", userDockWidth},
                {"persistedWidth", QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                    QStringLiteral("LUNA"), QStringLiteral("LUNA Library"))
                    .value(QStringLiteral("library/expandedDockWidth")).toInt()},
                {"windowWidth", host.width()}};
            // Compare global logical Y coordinates, not fractions of panel height.
            const int navButtonY = navigationToggle->mapTo(&host, QPoint()).y();
            const int docsButtonY = documentsToggle->mapTo(&host, QPoint()).y();
            // The two titlebar icons must share a real horizontal baseline;
            // checking each fold against its own header alone allowed the
            // paper-list button to remain 7px higher in every folded state.
            integrationRequire(qAbs(navButtonY - docsButtonY) <= 1,
                "Expanded library and paper header buttons are vertically misaligned");
            QJsonArray panelGeometry;
            auto capturePanels = [&](const QString& state, bool capture) {
                const QToolButton* visibleNavButton = navigationPanel->isHidden()
                    ? navRestore : navigationToggle;
                const QToolButton* visibleDocsButton = documentsPanel->isHidden()
                    ? docsRestore : documentsToggle;
                const int navCenterY = visibleNavButton->mapTo(&host,
                    visibleNavButton->rect().center()).y();
                const int docsCenterY = visibleDocsButton->mapTo(&host,
                    visibleDocsButton->rect().center()).y();
                integrationRequire(qAbs(navCenterY - docsCenterY) <= 1,
                    "Side-by-side library/papers icons are vertically staggered");
                integrationRequire(integrationWait([&] {
                    return (!navigationPanel->isHidden() ||
                        navRestore->mapTo(&host, QPoint()).y() == navButtonY) &&
                        (!documentsPanel->isHidden() ||
                        docsRestore->mapTo(&host, QPoint()).y() == docsButtonY);
                }), "Folded restore moved vertically away from its original header");
                // Pixel-precise horizontal center inside each ORIGINAL 36px rail.
                // This detects accidental left/right anchoring when the dock
                // shrinks or the main window height changes.
                if (navigationPanel->isHidden()) {
                    const int center = navRestore->mapTo(navSlot, QPoint(navRestore->width()/2, 0)).x();
                    integrationRequire(qAbs(center - navSlot->width()/2) <= 1,
                        "Folded navigation icon lost its original rail's horizontal center");
                }
                if (documentsPanel->isHidden()) {
                    const int center = docsRestore->mapTo(docsSlot, QPoint(docsRestore->width()/2, 0)).x();
                    integrationRequire(qAbs(center - docsSlot->width()/2) <= 1,
                        "Folded papers icon lost its original rail's horizontal center");
                }
                if (!capture) return;
                QJsonObject geometry{{"state", state}, {"height", host.height()},
                    {"navWidth", navSlot->width()}, {"docsWidth", docsSlot->width()},
                    {"expandedNavY", navButtonY}, {"expandedDocsY", docsButtonY},
                    {"restoreNavY", navRestore->mapTo(&host, QPoint()).y()},
                    {"restoreDocsY", docsRestore->mapTo(&host, QPoint()).y()}};
                panelGeometry.append(geometry);
                integrationRequire(host.grab().save(report + ".panels-" + state + ".png"),
                    "Native panel state screenshot could not be saved");
            };
            capturePanels(QStringLiteral("both-open"), true);
            for (int turn = 0; turn < 10; ++turn) {
                const bool paperOnlyFoldedInPlace = integrationPanelClick(host, navigationToggle) &&
                    integrationWait([&] { return navigationPanel->isHidden() &&
                        !documentsPanel->isHidden() && libraryDock->isVisible() &&
                        navSlot->width() == 36 && docsSlot->x() > navSlot->x() &&
                        libraryDock->width() < userDockWidth && buttonsVisible(); });
                result["paperOnlyDockGeometry"] = QJsonObject{
                    {"cycle", turn}, {"dockWidth", libraryDock->width()},
                    {"dockMinWidth", libraryDock->minimumWidth()},
                    {"dockMaxWidth", libraryDock->maximumWidth()},
                    {"navigationSlotWidth", navSlot->width()},
                    {"documentsSlotWidth", docsSlot->width()},
                    {"foldNavX", navRestore->mapTo(libraryDock, QPoint()).x()},
                    {"foldDocsX", docsRestore->mapTo(libraryDock, QPoint()).x()},
                    {"navigationHidden", navigationPanel->isHidden()},
                    {"documentsHidden", documentsPanel->isHidden()},
                    {"restoreButtonsVisible", buttonsVisible()}};
                integrationRequire(paperOnlyFoldedInPlace,
                    "Folding library moved the button to the wrong side of papers");
                capturePanels(QStringLiteral("library-folded"), turn == 0);
                integrationRequire(integrationPanelClick(host, documentsToggle) &&
                    integrationWait([&] { return navigationPanel->isHidden() &&
                        documentsPanel->isHidden() && libraryDock->isVisible() &&
                        libraryDock->width() <= 100 &&
                        navSlot->width() == 36 && docsSlot->width() == 36 &&
                        navRestore->mapTo(libraryDock, QPoint()).x() <
                            docsRestore->mapTo(libraryDock, QPoint()).x() &&
                        buttonsVisible(); }),
                    "Both folded slots were not adjacent at the window's left edge");
                capturePanels(QStringLiteral("both-folded"), turn == 0);
                const QSize beforeResize = host.size();
                host.resize(beforeResize.width(), beforeResize.height() - 100);
                QCoreApplication::processEvents();
                capturePanels(QStringLiteral("both-folded-short"), turn == 0);
                host.resize(beforeResize);
                QCoreApplication::processEvents();
                integrationRequire(integrationPanelClick(host, navRestore) &&
                    integrationWait([&] { return !navigationPanel->isHidden() &&
                        documentsPanel->isHidden() && libraryDock->isVisible() &&
                        navSlot->width() >= 225 && docsSlot->width() == 36 &&
                        navSlot->x() < docsSlot->x() && buttonsVisible(); }),
                    "Restoring navigation displaced the folded paper-list slot");
                capturePanels(QStringLiteral("papers-folded"), turn == 0);
                integrationRequire(integrationPanelClick(host, docsRestore) &&
                    integrationWait([&] { return !navigationPanel->isHidden() &&
                        !documentsPanel->isHidden() && libraryDock->isVisible() &&
                        buttonsVisible(); }),
                    "Restoring papers did not reopen their original slot");
                integrationRequire(qAbs(libraryDock->width() - userDockWidth) <= 4,
                    "Folding and restoring panels lost the user's saved dock width");
                integrationRequire(integrationWait([&] {
                    return qAbs(navSlot->width() - userNavigationWidth) <= 2 &&
                           qAbs(docsSlot->width() - userDocumentsWidth) <= 2;
                }), "Panel restore lost custom per-panel splitter widths");
                integrationRequire(!focus->isChecked(),
                    "Panel controls unexpectedly activated focus mode");
            }
            result["panelHeaderGeometry"] = panelGeometry;
            result["tenIndependentPanelToggleCycles"] = true;
            auto collapse = [&] {
                focus->setChecked(true);
                host.resize(host.screen()->availableGeometry().size() - QSize(24, 48)); host.move(8, 8);
                QCoreApplication::processEvents();
            }; collapse();
            auto* bar = tabs->tabBar(); integrationRequire(integrationClick(host, bar, bar->tabRect(tabs->indexOf(a)).center()), "Real tab mouse input failed");
            integrationRequire(integrationWait([&] { return host.current() == a; }), "Tab mouse click did not activate A");
            tabs->setCurrentWidget(b); tabs->setCurrentWidget(a);
            integrationRequire(qAbs(pa->getZoom() - 1.25) < .001 && qAbs(pb->getZoom() - 1.5) < .001, "Library rebinding reset independent document zoom");
            result["singleWindowTabsOpenDedupAndZoom"] = true;
            phase("active page previews and actual crop");
            focus->setChecked(false); tabs->setCurrentWidget(b);
            auto* preview = host.findChild<QAction*>(QStringLiteral("LunaPagePreview"));
            auto* grid = host.findChild<QListView*>(QStringLiteral("LunaPageGrid"));
            integrationRequire(preview && !preview->isChecked() && grid && !grid->isVisible() &&
                !host.findChild<QTabBar*>(QStringLiteral("LunaContentModes")),
                "Page-preview tab row was not removed from the default paper list");
            auto* nativeView = b->findChild<QMenu*>(QStringLiteral("menuView"));
            integrationRequire(nativeView && nativeView->actions().contains(preview),
                "Optional page preview is missing from the native View menu");
            preview->trigger();
            integrationRequire(integrationWait([&] { return preview->isChecked() && grid->isVisible() &&
                grid->model()->rowCount() == 3 &&
                !grid->model()->index(0, 0).data(Qt::DecorationRole).value<QPixmap>().isNull() &&
                grid->visualRect(grid->model()->index(0, 0)).top() == grid->visualRect(grid->model()->index(1, 0)).top(); }),
                "On-demand native page grid did not rebind to three pages/two columns");
            const auto third = grid->model()->index(2, 0); grid->scrollTo(third);
            integrationRequire(integrationWait([&] { return grid->viewport()->rect().contains(grid->visualRect(third).center()); }) &&
                integrationClick(host, grid->viewport(), grid->visualRect(third).center()), "Real page preview mouse input failed");
            integrationRequire(integrationWait([&] { const auto pages = b->getProgramController()->getPdfWidget()->getDrawWidget()->getCurrentPages(); return std::find(pages.begin(), pages.end(), pdf::PDFInteger(2)) != pages.end(); }), "Page preview did not navigate current B");
            tabs->setCurrentWidget(a);
            integrationRequire(grid->model()->rowCount() == 2 && preview->isChecked(),
                "On-demand page model did not rebind after switching to A");
            preview->trigger();
            integrationRequire(!preview->isChecked() && !grid->isVisible(),
                "Native page grid did not return to the clean paper-list view");
            collapse();
            const QString cropSourceA=a->getProgramController()->getOriginalFileName();
            integrationRequire(QFileInfo(cropSourceA).isFile(), "Crop source A was renamed or is missing");
            const QString thumbnail=luna::SidecarStorage::thumbnail(cropSourceA,QStringLiteral(".png"));
            auto* crop = a->findChild<QAction*>(QStringLiteral("LunaCropThumbnail")); integrationRequire(crop && crop->isEnabled(), "Active thumbnail crop action disabled"); crop->trigger();
            auto* draw = integrationSurface(a); QWidget* overlay = nullptr;
            integrationRequire(integrationWait([&] { overlay = draw->findChild<QWidget*>(QStringLiteral("LunaThumbnailCrop")); return overlay && overlay->isVisible(); }), "Shared library crop did not target A");
            integrationMouse(overlay, QEvent::MouseButtonPress, {50, 80}, Qt::LeftButton, Qt::LeftButton);
            integrationMouse(overlay, QEvent::MouseMove, {200, 200}, Qt::NoButton, Qt::LeftButton);
            integrationMouse(overlay, QEvent::MouseButtonRelease, {200, 200}, Qt::LeftButton, Qt::NoButton);
            const bool croppedA=integrationWait([&] { return QFileInfo::exists(thumbnail) && !QImage(thumbnail).isNull(); });
            const bool croppedB=QFileInfo::exists(luna::SidecarStorage::thumbnail(
                b->getProgramController()->getOriginalFileName(),QStringLiteral(".png")));
            result["cropDiagnostics"]=QJsonObject{
                {"aSourcePresent",QFileInfo(cropSourceA).isFile()},
                {"aThumbnailPresent",QFileInfo::exists(thumbnail)},
                {"aThumbnailValid",croppedA},
                {"bThumbnailPresent",croppedB}
            };write();
            integrationRequire(croppedA && !croppedB, "Crop wrote to the wrong PDF or no image");
            result["activeNativePagesAndCrop"] = true;
            phase("A highlight and real Ctrl+S"); integrationHighlight(host, a, report); result["realDragBlueBorderlessSelectionAndCtrlC"] = true;
            integrationRequire(integrationHighlights(b) == 0, "Integrated A annotation crossed to B");
            integrationRequire(integrationWait([&] { return ready(a); }), "A remained busy before close-cancel check");
            int cancelled = 0; QTimer cancel;
            QObject::connect(&cancel, &QTimer::timeout, &host, [&] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    if (auto* button = box->button(QMessageBox::Cancel)) { ++cancelled; button->click(); }
            });
            cancel.start(30); integrationSurface(a)->setFocus();
            integrationRequire(integrationKey('W', true), "Unsaved Ctrl+W injection failed");
            const bool cancelledKey = integrationWait([&] { return cancelled == 1 && !QApplication::activeModalWidget(); }); cancel.stop();
            integrationRequire(cancelledKey && host.isVisible() && host.documentCount() == 2 && a->getProgramController()->hasUnsavedChanges(), "Integrated Ctrl+W Cancel lost A");
            const int annotationsBeforeRetry = integrationHighlights(a);
            cancelled = 0; cancel.start(30); integrationSurface(a)->setFocus();
            integrationRequire(integrationKey('W', true) && integrationWait([&] { return cancelled == 1 && !QApplication::activeModalWidget(); }), "Repeated dirty Ctrl+W did not show Cancel"); cancel.stop();
            integrationRequire(host.current() == a && host.documentCount() == 2 && a->getProgramController()->hasUnsavedChanges() && integrationHighlights(a) == annotationsBeforeRetry, "Repeated Cancel changed the document or annotations");
            result["repeatedDirtyCtrlWCancelPreservesAnnotations"] = true;
            cancelled = 0; cancel.start(30);
            // Native caption metrics follow the Windows non-client DPI, which
            // need not equal QT_SCALE_FACTOR used for the client contents.
            const HWND nativeHost = reinterpret_cast<HWND>(host.winId());
            host.raise(); host.activateWindow(); SetForegroundWindow(nativeHost);
            integrationRequire(integrationWait([&] { return GetForegroundWindow() == nativeHost; }), "Caption close target did not become the foreground window");
            TITLEBARINFOEX captionInfo{}; captionInfo.cbSize = sizeof(captionInfo);
            SendMessage(nativeHost, WM_GETTITLEBARINFOEX, 0, reinterpret_cast<LPARAM>(&captionInfo));
            RECT captionCloseRect = captionInfo.rgrect[5];
            POINT closePoint{(captionCloseRect.left + captionCloseRect.right) / 2, (captionCloseRect.top + captionCloseRect.bottom) / 2};
            RECT captionFrame{}; GetWindowRect(nativeHost, &captionFrame);
            MONITORINFO captionMonitor{}; captionMonitor.cbSize = sizeof(captionMonitor);
            integrationRequire(GetMonitorInfo(MonitorFromWindow(nativeHost, MONITOR_DEFAULTTONEAREST), &captionMonitor), "Caption monitor work area unavailable");
            // A Qt minimum width can exceed the hosted desktop at 150%.
            // Keep the actual native X on-screen rather than letting Windows
            // clamp SetCursorPos to another application's caption button.
            if (!PtInRect(&captionMonitor.rcWork, closePoint)) {
                const int dx = qBound(int(captionMonitor.rcWork.left + 4), int(closePoint.x), int(captionMonitor.rcWork.right - 4)) - closePoint.x;
                const int dy = qBound(int(captionMonitor.rcWork.top + 4), int(closePoint.y), int(captionMonitor.rcWork.bottom - 4)) - closePoint.y;
                integrationRequire(SetWindowPos(nativeHost, HWND_TOP, captionFrame.left + dx, captionFrame.top + dy, 0, 0, SWP_NOSIZE), "Could not bring native caption on-screen");
                QCoreApplication::processEvents();
                SendMessage(nativeHost, WM_GETTITLEBARINFOEX, 0, reinterpret_cast<LPARAM>(&captionInfo));
                captionCloseRect = captionInfo.rgrect[5];
                closePoint = {(captionCloseRect.left + captionCloseRect.right) / 2, (captionCloseRect.top + captionCloseRect.bottom) / 2};
            }
            integrationRequire(captionCloseRect.right > captionCloseRect.left && captionCloseRect.bottom > captionCloseRect.top &&
                SendMessage(nativeHost, WM_NCHITTEST, 0, MAKELPARAM(closePoint.x, closePoint.y)) == HTCLOSE,
                "Windows caption close button geometry did not hit HTCLOSE");
            integrationRequire(SetCursorPos(closePoint.x, closePoint.y), "Could not move to native caption close button");
            POINT captionCursor{}; GetCursorPos(&captionCursor);
            const HWND captionTarget = GetAncestor(WindowFromPoint(captionCursor), GA_ROOT);
            result["captionCloseInput"] = QJsonObject{{"x", int(closePoint.x)}, {"y", int(closePoint.y)},
                {"actualX", int(captionCursor.x)}, {"actualY", int(captionCursor.y)}, {"targetIsShell", captionTarget == nativeHost}}; write();
            integrationRequire(captionCursor.x == closePoint.x && captionCursor.y == closePoint.y && captionTarget == nativeHost,
                "Native caption click did not target the shell at the requested position");
            INPUT caption[2]{}; caption[0].type = caption[1].type = INPUT_MOUSE; caption[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN; caption[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            integrationRequire(SendInput(2, caption, sizeof(INPUT)) == 2 && integrationWait([&] { return cancelled == 1 && !QApplication::activeModalWidget(); }), "Native title-bar X did not run close confirmation");
            const bool windowClosed = !host.isVisible(); cancel.stop();
            integrationRequire(!windowClosed && cancelled == 1 && host.documentCount() == 2, "Integrated window Cancel removed a tab");
            SetWindowPos(nativeHost, HWND_TOP, captionFrame.left, captionFrame.top, 0, 0, SWP_NOSIZE);
            result["integratedTabAndWindowCloseCancel"] = true;
            integrationRequire(integrationWait([&] { return ready(a) && a->findChild<QAction*>(QStringLiteral("actionSave"))->isEnabled(); }), "A did not become ready to save");
            integrationSurface(a)->setFocus(); integrationRequire(integrationKey('S', true), "Real Ctrl+S injection failed");
            integrationRequire(integrationWait([&] { return !a->getProgramController()->hasUnsavedChanges(); }), "Root Ctrl+S did not save A");
            integrationRequire(host.screen()->grabWindow(0).save(report + ".tabs.png"), "Could not capture integrated tabs");
            phase("B search through root shortcut and Save As collisions");
            tabs->setCurrentWidget(b); focus->setChecked(false); host.findChild<QLineEdit*>(QStringLiteral("LunaGlobalSearch"))->setFocus();
            integrationRequire(integrationWait([&] { return ready(b) && b->findChild<QAction*>(QStringLiteral("actionFind"))->isEnabled(); }), "B did not become ready for search");
            integrationRequire(integrationKey('F', true), "Real Ctrl+F injection failed"); QPointer<QDialog> search;
            integrationRequire(integrationWait([&] { for (auto* d : b->findChildren<QDialog*>()) if (d->isVisible() && d->inherits("pdf::PDFFindTextToolDialog")) search = d; return bool(search); }), "Root Ctrl+F did not open B search from library focus");
            integrationRequire(search->findChild<QLineEdit*>()->hasFocus() && integrationType("bravo") && integrationKey(VK_RETURN), "B search input failed");
            integrationRequire(integrationWait([&] { return search && search->windowTitle().contains("1/1"); }), "B typed search did not return 1/1");
            integrationRequire(host.screen()->availableGeometry().contains(search->frameGeometry()), "Integrated search popup extends off screen"); search->reject();
            const QString savedAPath=a->getProgramController()->getOriginalFileName();
            const QByteArray savedA=integrationBytes(savedAPath); int warnings=0, unexpectedSaveMessages=0;
            auto* nativeSaveAs = b->findChild<QAction*>(QStringLiteral("actionSave_As"));
            integrationRequire(integrationWait([&] { return ready(b) && nativeSaveAs && nativeSaveAs->isEnabled(); }), "B Save As remained busy after search");
            auto saveAs = [&](const QString& target) {
                bool selected = false; QTimer picker;
                QObject::connect(&picker, &QTimer::timeout, &host, [&] {
                    if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                        if (auto* yes = box->button(QMessageBox::Yes)) yes->click();
                        else if (auto* ok = box->button(QMessageBox::Ok)) {
                            if (box->windowTitle() == QStringLiteral("저장 경로 충돌")) ++warnings;
                            else ++unexpectedSaveMessages;
                            result["saveAsMessageTitle"] = box->windowTitle(); write(); ok->click();
                        }
                    } else if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                        if (!selected) { selected = true; dialog->setDirectory(QFileInfo(target).absolutePath()); dialog->selectFile(target);
                            if (auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) field->setText(QFileInfo(target).absoluteFilePath());
                            QTimer::singleShot(0, dialog, [dialog] { QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection); }); }
                    }
                }); picker.start(30); b->findChild<QAction*>(QStringLiteral("actionSave_As"))->trigger(); picker.stop(); return selected;
            };
            const bool selectedCollision = saveAs(savedAPath);
            result["collisionDialogSelected"] = selectedCollision; result["collisionWarnings"] = warnings;
            result["unexpectedSaveMessages"] = unexpectedSaveMessages;
            result["collisionAUnchanged"] = QFileInfo(savedAPath).isFile() && integrationBytes(savedAPath) == savedA;
            result["collisionBPathUnchanged"] = DocumentClaim::identity(b->getProgramController()->getOriginalFileName()) == DocumentClaim::identity(liveBSource()); write();
            integrationRequire(selectedCollision && warnings == 1 && unexpectedSaveMessages == 0 && result["collisionAUnchanged"].toBool() && result["collisionBPathUnchanged"].toBool(), "Save As collision changed A or rebound B");
            const QString copy = QFileInfo(liveBSource()).absolutePath() + "/B-copy.pdf";
            integrationRequire(saveAs(copy) && unexpectedSaveMessages == 0 && QFileInfo::exists(copy) && DocumentClaim::identity(b->getProgramController()->getOriginalFileName()) == DocumentClaim::identity(copy), "Save As did not update B path");
            integrationRequire(host.open(copy) == b && host.documentCount() == 2, "Saved path was not deduplicated");
            auto* originalB = host.open(liveBSource()); integrationRequire(originalB && originalB != b && host.documentCount() == 3, "Old B path was not released after Save As");
            integrationRequire(integrationWait([&] { return ready(originalB); }), "Original B did not load after Save As");
            // Real Windows Ctrl+W must close the active PDF tab, not the LUNA
            // application or any other tab.
            originalB->getProgramController()->getPdfWidget()->setFocus();
            integrationRequire(integrationKey('W', true), "Real Ctrl+W injection failed for original B");
            integrationRequire(integrationWait([&] {
                return host.isVisible() && host.documentCount() == 2 &&
                    tabs->indexOf(originalB) == -1 && tabs->indexOf(a) >= 0 &&
                    tabs->indexOf(b) >= 0;
            }), "Ctrl+W closed LUNA or the wrong PDF tab");
            tabs->setCurrentWidget(b);
            b->getProgramController()->getPdfWidget()->setFocus();
            integrationRequire(integrationKey('W', true), "Real Ctrl+W injection failed for B copy");
            integrationRequire(integrationWait([&] {
                return host.isVisible() && host.documentCount() == 1 &&
                    tabs->indexOf(b) == -1 && tabs->indexOf(a) >= 0;
            }), "Second Ctrl+W closed LUNA or damaged A");
            result["ctrlWClosesOnlyActiveTabAndPreservesWindow"] = true;
            result["rootShortcutsSearchSaveAsAndSurvivor"] = true;
            phase("context-only memo, search and paired move");
            integrationRequire(integrationWait([&] { list = integrationList(host, a->getProgramController()->getOriginalFileName(), &paper); return list && paper; }), "A paper card missing before memo"); list->scrollToItem(paper);
            const QRect card = list->visualItemRect(paper);
            integrationRequire(card.height() == 322 && list->viewMode() == QListView::ListMode && !list->isWrapping(), "Stacked full-width thumbnail paper card layout changed");
            const QPoint memoLocation(card.left() + 160, card.top() + 293);
            // Regression gate: plain left-click MUST NOT enter memo editing.
            integrationRequire(integrationClick(host, list->viewport(), memoLocation), "Real memo selection mouse input failed");
            QElapsedTimer noAccidentalEdit; noAccidentalEdit.start();
            integrationRequire(integrationWait([&] { return noAccidentalEdit.elapsed() >= 250; }, 1000) &&
                !list->findChild<QLineEdit*>(QStringLiteral("LunaPaperMemoEditor")),
                "Accidental left click opened memo editor");
            QLineEdit* edit = nullptr;
            // Folder/sidecar discovery may replace QListWidgetItem instances
            // asynchronously. Re-resolve the visible card on every assertion;
            // never trust a QListWidgetItem* captured before the edit.
            auto liveMemo = [&](const QString& expected) {
                QListWidgetItem* currentCard = nullptr;
                QListWidget* currentList = integrationList(host, a->getProgramController()->getOriginalFileName(), &currentCard);
                if (!currentList || !currentCard || !currentList->isVisible()) {
                    result["memoCommitDiagnostics"] = QJsonObject{
                        {"cardFound", bool(currentCard)},
                        {"listVisible", currentList && currentList->isVisible()}};
                    return false;
                }
                list = currentList;
                paper = currentCard;
                const QString path = currentCard->data(Qt::UserRole).toString();
                const QString key = QString::fromLatin1(
                    QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
                QSettings saved(QSettings::defaultFormat(), QSettings::UserScope,
                                QStringLiteral("LUNA"), QStringLiteral("LUNA Library"));
                const bool modelMatches = currentCard->data(Qt::UserRole + 4).toString() == expected;
                const bool tipMatches = currentCard->toolTip().contains(expected);
                const bool diskMatches = saved.value(QStringLiteral("library/memos/") + key).toString() == expected;
                // Only booleans: no personal file paths or memo content in a
                // public native diagnostic. This also distinguishes a stale
                // list pointer from a genuinely failed persistence write.
                result["memoCommitDiagnostics"] = QJsonObject{
                    {"cardFound", true}, {"listVisible", true},
                    {"modelMatches", modelMatches}, {"tipMatches", tipMatches},
                    {"localSettingsMatch", diskMatches},
                    {"editorOpen", bool(list->findChild<QLineEdit*>(
                        QStringLiteral("LunaPaperMemoEditor")))}};
                return modelMatches && tipMatches && diskMatches;
            };
            auto openContextMemo = [&] {
                QListWidgetItem* currentCard = nullptr;
                QListWidget* currentList = integrationList(host, a->getProgramController()->getOriginalFileName(), &currentCard);
                if (!currentList || !currentCard) return false;
                list = currentList;
                paper = currentCard;
                list->scrollToItem(paper);
                QCoreApplication::processEvents();
                const QRect liveCard = list->visualItemRect(paper);
                const QPoint currentMemoLocation(liveCard.left() + 160, liveCard.top() + 293);
                if (liveCard.height() != 322 ||
                    !list->viewport()->rect().contains(currentMemoLocation)) return false;
                bool chosen = false;
                QTimer menuPicker;
                QObject::connect(&menuPicker, &QTimer::timeout, &host, [&] {
                    if (chosen) return;
                    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    if (!menu) return;
                    for (auto* action : menu->actions()) {
                        if (action->objectName() != QStringLiteral("LunaEditPaperMemo")) continue;
                        chosen = true;
                        menu->setActiveAction(action);
                        integrationKey(VK_RETURN);
                        break;
                    }
                });
                menuPicker.start(25);
                const bool clicked = integrationClick(host, list->viewport(), currentMemoLocation, true);
                const bool focused = clicked && integrationWait([&] {
                    edit = list->findChild<QLineEdit*>(QStringLiteral("LunaPaperMemoEditor"));
                    return chosen && edit && edit->hasFocus();
                });
                menuPicker.stop();
                return focused;
            };
            integrationRequire(openContextMemo(), "Right-click paper memo context menu did not focus editor");
            integrationRequire(integrationType(QStringLiteral("초기 메모")) && integrationKey(VK_RETURN), "Real memo typing/Enter failed");
            integrationRequire(integrationWait([&] { return liveMemo(QStringLiteral("초기 메모")); }),
                               "Memo Enter did not persist in live card, tooltip and local settings");
            integrationRequire(openContextMemo(), "Right-click memo edit did not reopen");
            integrationRequire(integrationKey('A', true) && integrationType(memo), "Memo replacement input failed");
            auto* query = host.findChild<QLineEdit*>(QStringLiteral("LunaGlobalSearch")); integrationRequire(integrationClick(host, query, query->rect().center()), "Memo focus-out click failed");
            integrationRequire(integrationWait([&] { return liveMemo(memo); }),
                               "Memo focus-out did not persist in live card, tooltip and local settings");
            integrationRequire(integrationType(QStringLiteral("724")), "Memo search keyboard input failed");
            integrationRequire(integrationWait([&] { return query->text() == QStringLiteral("724") &&
                liveMemo(memo) && !paper->isHidden(); }),
                               "Paper memo search excluded the persisted A card"); query->clear();
            integrationRequire(host.screen()->grabWindow(0).save(report + ".memo.png"), "Could not capture integrated memo");
            if(qEnvironmentVariableIntValue("LUNA_TRANSLATION_FIXTURE")==1) {
                phase("native paper translation attach, open and unlink");
                const QString original=a->getProgramController()->getOriginalFileName();
                const QString pdf=QDir(QFileInfo(original).absolutePath()).filePath(QStringLiteral("Z-translation-fixture.pdf"));
                integrationRequire(QFile::copy(original,pdf),"Could not stage the synthetic translation");
                const QByteArray before=integrationBytes(pdf);
                auto context=[&](const QString& path,const QString& actionName,bool picker) {
                    QListWidgetItem* item=nullptr;
                    auto* widget=integrationList(host,path,&item);
                    if(!widget||!item||!widget->isVisible())return false;
                    widget->scrollToItem(item,QAbstractItemView::PositionAtCenter);
                    QRect previous;
                    QElapsedTimer stable;
                    stable.start();
                    QPoint point;
                    const bool targetReady=integrationWait([&] {
                        widget=integrationList(host,path,&item);
                        if(!widget||!item||item->isHidden()||!widget->isVisible()) {
                            previous={};stable.restart();return false;
                        }
                        const QRect local=widget->visualItemRect(item);
                        point=local.center();
                        auto* viewport=widget->viewport();
                        const QRect global(viewport->mapToGlobal(local.topLeft()),local.size());
                        if(global!=previous) { previous=global;stable.restart(); }
                        return stable.elapsed()>=150 && viewport->rect().contains(point) &&
                            widget->itemAt(point)==item &&
                            QApplication::widgetAt(viewport->mapToGlobal(point))==viewport;
                    });
                    if(!targetReady) {
                        result["nativeTranslationMenu"]=QJsonObject{{"action",actionName},{"targetReady",false}};
                        qWarning("Translation menu target did not settle: %s", qPrintable(actionName));
                        return false;
                    }
                    bool chosen=false,selected=!picker;
                    bool popupSeen=false,actionSeen=false,enabled=false,keyQueued=false;
                    QTimer timer;
                    QObject::connect(&timer,&QTimer::timeout,&host,[&] {
                        if(picker && chosen && !selected) {
                            if(auto* d=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                                d->setDirectory(QFileInfo(pdf).absolutePath());
                                d->selectFile(pdf);
                                if(auto* field=d->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) field->setText(pdf);
                                selected=DocumentClaim::identity(d->selectedFiles().value(0))==DocumentClaim::identity(pdf);
                                QMetaObject::invokeMethod(d,selected?"accept":"reject",Qt::DirectConnection);
                            }
                        }
                        if(chosen)return;
                        auto* menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        if(!menu)return;
                        popupSeen=true;
                        for(auto* action:menu->actions())if(action->objectName()==actionName) {
                            actionSeen=true;enabled=action->isEnabled();
                            if(enabled) {
                                menu->setActiveAction(action);
                                if(menu->activeAction()==action) {
                                    keyQueued=integrationKey(VK_RETURN);
                                    chosen=keyQueued;
                                    if(chosen)return;
                                }
                            }
                            break;
                        }
                        if(!chosen)menu->close();
                    });
                    timer.start(25);
                    const bool clicked=integrationClick(host,widget->viewport(),point,true);
                    // SendInput only queues the mouse events. Pump the native
                    // menu and modal picker before stopping their timer.
                    const bool completed=clicked && integrationWait([&] { return chosen&&selected; });
                    timer.stop();
                    result["nativeTranslationMenu"]=QJsonObject{
                        {"action",actionName},{"targetReady",targetReady},{"clickQueued",clicked},
                        {"popupSeen",popupSeen},{"actionSeen",actionSeen},{"enabled",enabled},
                        {"keyQueued",keyQueued},{"actionChosen",chosen},{"fileSelected",selected}};
                    if(!completed) {
                        qWarning("Translation menu %s: native click=%d, action=%d, file=%d",
                                 qPrintable(actionName),clicked,chosen,selected);
                        if(auto* d=qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))d->reject();
                        if(auto* m=qobject_cast<QMenu*>(QApplication::activePopupWidget()))m->close();
                    }
                    return completed;
                };
                integrationRequire(context(original,QStringLiteral("LunaAddTranslation"),true),"Native Add Translation menu or PDF picker failed");
                QListWidgetItem* child=nullptr;
                QListWidget* childList=nullptr;
                integrationRequire(integrationWait([&] {
                    childList=integrationList(host,pdf,&child);
                    return childList&&child&&!child->isHidden()&&child->data(Qt::UserRole+14).toBool();
                }),"Translation did not appear as a distinct child");
                integrationRequire(integrationBytes(pdf)==before && integrationBytes(original)==savedA,
                    "Attach unexpectedly changed a PDF");
                childList->scrollToItem(child);
                QCoreApplication::processEvents();
                childList=integrationList(host,pdf,&child);
                integrationRequire(childList && child && integrationClick(host,childList->viewport(),childList->visualItemRect(child).center()),
                    "Native translation row click failed");
                integrationRequire(integrationWait([&] {
                    return host.documentCount()==2 && ready(host.current()) &&
                        DocumentClaim::identity(host.current()->getProgramController()->getOriginalFileName())==DocumentClaim::identity(pdf);
                }),"Translation did not open in its own tab");
                integrationRequire(host.closeTab(tabs->indexOf(host.current())) && host.documentCount()==1,
                    "Could not close only the translation fixture tab");
                integrationRequire(integrationWait([&] {
                    return host.current()==a && ready(a) && host.isActiveWindow() &&
                           !QApplication::activePopupWidget() && !QApplication::activeModalWidget();
                }),"Returning from the translation tab did not restore the original reader and focus");
                integrationRequire(context(pdf,QStringLiteral("LunaDetachTranslation"),false),"Native Unlink Translation menu failed");
                integrationRequire(integrationWait([&] {
                    auto* widget=integrationList(host,pdf,&child);
                    return widget&&child&&!child->data(Qt::UserRole+14).toBool();
                }) && integrationBytes(pdf)==before && integrationBytes(original)==savedA,
                    "Unlink removed, moved or modified a PDF");
                result["nativeTranslationAddOpenUnlink"]=true;
            }
            const QString sourceAForMove=a->getProgramController()->getOriginalFileName();
            const QString sourceThumbnail=luna::SidecarStorage::thumbnail(sourceAForMove,QStringLiteral(".png"));
            const QByteArray originalThumb=integrationBytes(sourceThumbnail);
            integrationRequire(QFileInfo(sourceAForMove).isFile() &&
                integrationBytes(sourceAForMove)==savedA && !originalThumb.isEmpty(),
                "A PDF or its cropped thumbnail disappeared before the paired move");
            const QString moved=QFileInfo(sourceAForMove).absolutePath()+"/Moved";QDir().mkpath(moved);
            bool menuChosen = false; QTimer moveUi;
            QObject::connect(&moveUi, &QTimer::timeout, &host, [&] {
                if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) integrationDirectory(dialog, moved);
                else if (!menuChosen) if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
                    for (auto* action : menu->actions()) if (action->text().startsWith(QStringLiteral("PDF와 썸네일 이동"))) { menuChosen = true; menu->setActiveAction(action); integrationKey(VK_RETURN); break; }
            });
            // The memo edits and live metadata refresh above may replace list
            // items and move their rows. The old 'card' rect was captured
            // before those operations and can right-click a different PDF.
            QListWidgetItem* movePaper = nullptr;
            QListWidget* moveList = nullptr;
            // The unlink refresh can clear/repopulate the list in separate
            // event-loop turns. Sample the next stable exact card, not a
            // pointer obtained before the refresh. Still use real mouse input.
            integrationRequire(integrationWait([&] {
                movePaper = nullptr;
                moveList = integrationList(host, sourceAForMove, &movePaper);
                if (!moveList || !movePaper || !moveList->isVisible() ||
                    !moveList->viewport()->isVisible()) return false;
                moveList->scrollToItem(movePaper, QAbstractItemView::PositionAtCenter);
                const QPoint candidatePoint = moveList->visualItemRect(movePaper).center();
                return moveList->viewport()->rect().contains(candidatePoint) &&
                       moveList->itemAt(candidatePoint) == movePaper;
            }, 4000), "Exact paper card did not settle before real move input");
            const QPoint movePoint = moveList->visualItemRect(movePaper).center();
            const bool movingExpectedCard =
                moveList->viewport()->rect().contains(movePoint) &&
                moveList->itemAt(movePoint) == movePaper &&
                DocumentClaim::identity(movePaper->data(Qt::UserRole).toString()) ==
                    DocumentClaim::identity(sourceAForMove);
            result["moveClickedExpectedCard"] = movingExpectedCard;
            integrationRequire(movingExpectedCard, "Move target changed after memo/list refresh");
            moveUi.start(30);
            integrationRequire(integrationClick(host, moveList->viewport(), movePoint, true),
                "Real move context-menu mouse input failed");
            const QString movedPdf=moved+"/"+QFileInfo(sourceAForMove).fileName();
            const QString movedThumb = luna::SidecarStorage::thumbnail(movedPdf, QStringLiteral(".png"));
            const bool moveReopened = integrationWait([&] {
                return QFileInfo::exists(movedPdf) && ready(a) &&
                    !a->property("LunaMoveRestorePending").toBool() &&
                    DocumentClaim::identity(a->getProgramController()->getOriginalFileName()) ==
                    DocumentClaim::identity(movedPdf);
            });
            moveUi.stop();
            result["pairedMoveDiagnostics"] = QJsonObject{
                {"menuChosen", menuChosen},
                {"movedPdfExists", QFileInfo::exists(movedPdf)},
                {"originalPdfExists", QFileInfo::exists(sourceAForMove)},
                {"thumbnailMoved", QFileInfo::exists(movedThumb)},
                {"editorReady", ready(a)},
                {"editorHasDocument", bool(a->getProgramController()->getDocument())},
                {"moveRestorePending", a->property("LunaMoveRestorePending").toBool()},
                {"sourceOpenAtMove", a->property("LunaMoveSourceOpened").toBool()},
                {"fileMoveSucceeded", a->property("LunaMoveFileSucceeded").toBool()},
                {"claimAccepted", a->property("LunaMoveClaimAccepted").toBool()},
                {"controllerPathIdentity", DocumentClaim::identity(a->getProgramController()->getOriginalFileName())},
                {"expectedPathIdentity", DocumentClaim::identity(movedPdf)},
                {"tabCount", host.documentCount()}};
            write();
            integrationRequire(moveReopened, "PDF move did not reopen the same A tab");
            integrationRequire(menuChosen && !QFileInfo::exists(sourceAForMove) && !QFileInfo::exists(sourceThumbnail) &&
                integrationBytes(movedPdf)==savedA && integrationBytes(movedThumb)==originalThumb && host.documentCount()==1,
                "Paired move lost bytes or duplicated the tab");
            QTimer selectMoved; QObject::connect(&selectMoved, &QTimer::timeout, &host, [&] { if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) integrationDirectory(dialog, moved); });
            selectMoved.start(30); location->click(); selectMoved.stop();
            integrationRequire(integrationWait([&] { list = integrationList(host, movedPdf, &paper); return list && paper && paper->data(Qt::UserRole + 4).toString() == memo; }), "Memo did not follow A into its new folder");
            result["memoNativeInputSearchAndPdfThumbnailMove"] = true;
            result["movedPdf"] = movedPdf;
        }
        integrationRequire(host.screen()->grabWindow(0).save(report + ".final.png"), "Could not capture final integrated window");
        integrationLayouts(host, report);
        integrationRequire(integrationWait([&] { return ready(host.current()); }), "Reader remained busy after layout captures");
        phase("repeated Ctrl+W across two, one and empty documents");
        QString reopenPath = host.current()->getProgramController()->getOriginalFileName();
        // Closing the final tab can legitimately rename a verified-title PDF
        // on disk. Follow that SAME article, not a now-obsolete filename.
        // This integration fixture owns exactly one PDF inside the Moved folder.
        auto followRealReopenPath = [&]() {
            const QFileInfo original(reopenPath);
            if (!original.isFile() || original.isSymLink()) {
                const QDir directory(original.absolutePath());
                QStringList candidates;
                for (const QFileInfo& candidate : directory.entryInfoList(
                         QDir::Files | QDir::NoSymLinks)) {
                    if (candidate.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0)
                        candidates.append(candidate.absoluteFilePath());
                }
                if (candidates.size() != 1) return false;
                result["verifiedTitleRenameFollowedAfterClose"] = true;
                result["renamedFrom"] = reopenPath;
                reopenPath = candidates.constFirst();
            }
            result["actualReopenPath"] = reopenPath;
            return QFileInfo(reopenPath).isFile();
        };
        integrationRequire(followRealReopenPath(), "Moved PDF unavailable before Ctrl+W");
        auto keyClose = [&](int focusKind) {
            auto* focus = host.findChild<QAction*>(QStringLiteral("LunaFocusMode")); focus->setChecked(focusKind == 0 || focusKind == 3);
            if (focus->isChecked()) { const QSize available = host.screen()->availableGeometry().size(); host.resize(available - QSize(24, 48)); host.move(8, 8); }
            host.raise(); host.activateWindow(); SetForegroundWindow(reinterpret_cast<HWND>(host.winId())); QCoreApplication::processEvents();
            if (focusKind == 0) {
                const QPointer<Editor> expected = host.current();
                integrationRequire(expected && integrationSurface(expected),
                    "Expected reader missing before Ctrl+W");
                integrationSurface(expected)->setFocus();
                // Entering focus mode, resizing, and activating the native
                // reader can restart its asynchronous layout work. Test a
                // single real key after the same editor becomes closable
                // again, preserving the production guard against busy close.
                integrationRequire(integrationWait([&] {
                    return expected && host.current() == expected &&
                           (host.documentCount() == 0
                                ? !expected->getProgramController()->getDocument()
                                : ready(expected) && !expected->getProgramController()->getIsBusy());
                }, 4000), "Reader did not become closable after focus-mode activation");
            }
            else if (focusKind == 1) {
                auto* query = host.findChild<QLineEdit*>(QStringLiteral("LunaGlobalSearch"));
                integrationRequire(integrationClick(host, query, query->rect().center()), "Search focus click failed");
                integrationRequire(integrationWait([&] { return query->hasFocus(); }), "Search did not receive focus");
            } else if (focusKind == 2) {
                QListWidgetItem* card = nullptr;
                QListWidget* list = nullptr;
                integrationRequire(integrationWait([&] {
                    if (!followRealReopenPath()) return false;
                    card = nullptr;
                    list = integrationList(host, reopenPath, &card);
                    return list && card && list->isVisible() && list->viewport()->isVisible();
                }, 4000), "Actual renamed paper card missing after last-tab close");
                list->scrollToItem(card);
                QCoreApplication::processEvents();
                const QPoint point = list->visualItemRect(card).center();
                integrationRequire(list->viewport()->rect().contains(point) &&
                    integrationClick(host, list->viewport(), point), "Paper-list focus click failed");
                integrationRequire(integrationWait([&] { return list->hasFocus(); }), "Paper list did not receive focus");
            } else if (auto* widget = QApplication::focusWidget()) widget->clearFocus();
            const int delivered = host.property("LunaCtrlWKeys").toInt();
            integrationRequire(integrationKey('W', true) && integrationWait([&] { return host.property("LunaCtrlWKeys").toInt() == delivered + 1; }), "Ctrl+W was not intercepted in the actual focus context");
            QElapsedTimer settle; settle.start(); integrationWait([&] { return settle.elapsed() >= 120; }, 2000);
            DWORD processCode = 0;
            integrationRequire(host.isVisible() && IsWindowVisible(reinterpret_cast<HWND>(host.winId())) &&
                GetExitCodeProcess(GetCurrentProcess(), &processCode) && processCode == STILL_ACTIVE && !host.property("LunaAboutToQuit").toInt(), "Ctrl+W terminated the native window/process");
            host.trace("close-key-observed", host.current());
        };
        if (!restore) {
            QPointer<Editor> first = host.current();
            auto* second = host.open(liveBSource());
            integrationRequire(second && integrationWait([&] {
                return host.current() == second && ready(second) &&
                    !second->getProgramController()->getIsBusy() &&
                    !second->property("LunaMoveRestorePending").toBool();
            }) && host.documentCount() == 2, "Two-document repeated-close setup failed");
            integrationRequire(!second->getProgramController()->hasUnsavedChanges(),
                "Freshly reopened second PDF unexpectedly has unsaved changes");
            keyClose(0);
            integrationRequire(integrationWait([&] {
                return host.documentCount() == 1 && first && host.current() == first;
            }, 3000), "First of two Ctrl+W keys did not leave the intended first document active");
            keyClose(1); integrationRequire(host.documentCount() == 0, "Second Ctrl+W did not leave an empty window");
            keyClose(2); integrationRequire(host.documentCount() == 0, "Third Ctrl+W changed the empty document state");
        } else {
            keyClose(0); integrationRequire(host.documentCount() == 0, "Single-document Ctrl+W did not leave an empty window");
            keyClose(1); keyClose(2);
        }
        result["ctrlWLastPdfLeavesEmptyLunaWindow"] = true;
        const QPointer<Editor> emptyEditor = host.current(); const int creations = host.property("LunaEditorCreations").toInt();
        for (int press = 0; press < 10; ++press) {
            host.trace("empty-repeat-before", host.current()); keyClose(press % 4); host.trace("empty-repeat-after", host.current());
            integrationRequire(host.current() == emptyEditor && host.property("LunaEditorCreations").toInt() == creations && host.documentCount() == 0, "Empty Ctrl+W repeatedly creates and disposes Editors");
        }
        result["emptyCtrlWEditorCreationsBefore"] = creations; result["emptyCtrlWEditorCreationsAfter"] = host.property("LunaEditorCreations").toInt();
        result["emptyCtrlWTenStable"] = true;
        integrationRequire(integrationWait(followRealReopenPath), "Renamed PDF missing before reopening");
        auto* reopened = host.open(reopenPath);
        integrationRequire(reopened == emptyEditor && integrationWait([&] { return ready(reopened); }) && integrationHighlights(reopened) == 1, "Reopening after repeated empty Ctrl+W lost the document or annotation");
        auto* query = host.findChild<QLineEdit*>(QStringLiteral("LunaGlobalSearch")); query->setFocus();
        integrationRequire(integrationKey('F', true), "PDF search focus setup failed"); QPointer<QDialog> find;
        integrationRequire(integrationWait([&] { for (auto* d : reopened->findChildren<QDialog*>()) if (d->isVisible() && d->inherits("pdf::PDFFindTextToolDialog")) find = d; return bool(find); }), "PDF search popup did not reopen");
        const int delivered = host.property("LunaCtrlWKeys").toInt();
        integrationRequire(find->findChild<QLineEdit*>()->hasFocus() && integrationKey('W', true) && integrationWait([&] { return host.property("LunaCtrlWKeys").toInt() == delivered + 1 && host.documentCount() == 0 && host.isVisible(); }), "Ctrl+W from PDF search did not safely close its document");
        result["repeatedCtrlWFocusReopenAndPdfSearch"] = true;
        integrationRequire(integrationWait(followRealReopenPath), "Renamed PDF missing before File Close");
        auto* fileCloseEditor = host.open(reopenPath);
        integrationRequire(fileCloseEditor && integrationWait([&] { return ready(fileCloseEditor); }), "Native File Close reopen failed");
        auto* fileClose = fileCloseEditor->findChild<QAction*>(QStringLiteral("actionClose"));
        integrationRequire(fileClose && fileClose->isEnabled(), "Original native File Close is unavailable"); fileClose->trigger();
        integrationRequire(integrationWait([&] { return host.isVisible() && host.documentCount() == 0 && host.current() == fileCloseEditor && !fileCloseEditor->getProgramController()->getDocument(); }), "Native File Close left stale ownership or closed LUNA");
        host.trace("native-file-close-observed", host.current()); result["nativeFileCloseKeepsEmptyReader"] = true;
        phase("user sequence: close third and initial Editor, preserve second");
        QTemporaryDir sequenceFiles; integrationRequire(sequenceFiles.isValid(), "User-sequence temporary directory failed");
        QStringList sequencePaths;
        integrationRequire(integrationWait(followRealReopenPath), "Renamed PDF missing before sequence copy");
        for (const auto* name : {"A.pdf", "B.pdf", "C.pdf"}) {
            const QString path = sequenceFiles.filePath(QString::fromLatin1(name));
            integrationRequire(QFile::copy(reopenPath, path), "User-sequence disposable PDF copy failed"); sequencePaths.append(path);
        }
        QPointer<Editor> sequenceA = host.open(sequencePaths[0], "user-sequence-explicit-open");
        integrationRequire(sequenceA && integrationWait([&] { return ready(sequenceA); }), "Sequence A did not load");
        QPointer<Editor> sequenceB = host.open(sequencePaths[1], "user-sequence-explicit-open");
        integrationRequire(sequenceB && integrationWait([&] { return ready(sequenceB); }), "Sequence B did not load");
        QPointer<Editor> sequenceC = host.open(sequencePaths[2], "user-sequence-explicit-open");
        integrationRequire(sequenceC && integrationWait([&] { return ready(sequenceC); }), "Sequence C did not load");
        integrationSurface(sequenceC)->setFocus(); integrationRequire(integrationKey('W', true) && integrationWait([&] { return !sequenceC && host.documentCount() == 2; }), "Sequence third Editor did not close");
        tabs->setCurrentWidget(sequenceA); integrationSurface(sequenceA)->setFocus();
        integrationRequire(integrationKey('W', true) && integrationWait([&] { return !sequenceA && host.current() == sequenceB && host.documentCount() == 1; }), "Sequence initial Editor close damaged second Editor");
        integrationRequire(ready(sequenceB) && integrationHighlights(sequenceB) == 1 && IsWindowVisible(reinterpret_cast<HWND>(host.winId())), "Sequence surviving document or native shell disappeared");
        integrationRequire(integrationKey('F', true) && integrationWait([&] { for (auto* dialog : sequenceB->findChildren<QDialog*>()) if (dialog->isVisible() && dialog->inherits("pdf::PDFFindTextToolDialog")) { dialog->reject(); return true; } return false; }), "Search failed after destroying the initial Editor");
        host.trace("user-sequence-survivor", sequenceB); result["userSequenceThirdThenInitialEditorDestroyedSurvivorSearch"] = true;
        integrationSurface(sequenceB)->setFocus(); integrationRequire(integrationKey('W', true) && integrationWait([&] { return host.documentCount() == 0 && host.current() == sequenceB; }), "Sequence final close did not retain empty Editor");
        if (!restore) {
            auto* savedFocus = host.findChild<QAction*>(QStringLiteral("LunaFocusMode"));
            auto* savedNav = host.findChild<QWidget*>(QStringLiteral("LunaNavigation"));
            auto* savedDocs = host.findChild<QWidget*>(QStringLiteral("LunaDocuments"));
            auto* savedNavAction = host.findChild<QAction*>(QStringLiteral("LunaToggleNavigation"));
            auto* savedDocsAction = host.findChild<QAction*>(QStringLiteral("LunaToggleDocuments"));
            integrationRequire(savedFocus && savedNav && savedDocs && savedNavAction && savedDocsAction,
                "Sidebar persistence test setup missing");
            savedFocus->setChecked(false);
            if (!savedNav->isHidden()) savedNavAction->trigger();
            if (savedDocs->isHidden()) savedDocsAction->trigger();
            savedFocus->setChecked(true);
            integrationRequire(savedNav->isHidden() && !savedDocs->isHidden() && savedFocus->isChecked(),
                "Could not prepare independent sidebar layout before restart");
            result["savedSidebarLayoutForRestart"] = true;
        }
        integrationRequire(integrationKey('Q', true) && integrationWait([&] { return !host.isVisible() && host.property("LunaClosing").toBool(); }), "Real Ctrl+Q did not exit LUNA normally");
        result["ctrlQNormalExit"] = true; result["accepted"] = true; phase("passed"); qApp->exit(0);
    } catch (const std::exception& error) {
        result["error"] = QString::fromUtf8(error.what()); result["accepted"] = false; write();
        if (host.screen()) host.screen()->grabWindow(0).save(report + ".failure.png"); qApp->exit(1);
    }
}

#endif
int runTabbedLibrary(const QStringList& files, const QString& report, bool restore) {
    installPerformanceCollector();
    qApp->setProperty("lunaNativeSessions", true);
    if (!report.isEmpty()) qApp->setProperty("LunaLifecycleTracePath", report + ".lifecycle.jsonl");
    const bool previousQuitPolicy = qApp->quitOnLastWindowClosed();
    qApp->setQuitOnLastWindowClosed(false);
    if (!qEnvironmentVariable("LUNA_UI_AUDIT").isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QFileInfo(qEnvironmentVariable("LUNA_UI_AUDIT")).absolutePath() + "/settings");
        QSettings(QSettings::IniFormat, QSettings::UserScope, "LUNA", "LUNA Library").setValue("library/root", qEnvironmentVariable("LUNA_AUDIT_ROOT"));
    }
    // All normal Explorer .pdf launches must reuse the one tabbed shell.
    // CI native/Chrome audits deliberately isolate their processes instead.
    std::unique_ptr<WindowRelay> windowRelay;
    if (report.isEmpty() && qEnvironmentVariableIsEmpty("LUNA_UI_AUDIT")) {
        windowRelay = std::make_unique<WindowRelay>();
        const auto owner = windowRelay->claimOrForward(files);
        if (owner == WindowRelay::Result::Forwarded) {
            qApp->setQuitOnLastWindowClosed(previousQuitPolicy);
            return 0;  // Existing window acknowledged the new PDF batch.
        }
        if (owner == WindowRelay::Result::Error) {
            QMessageBox::warning(nullptr, QStringLiteral("LUNA 창 연결 실패"),
                QStringLiteral("이미 실행 중인 LUNA에 PDF를 전달할 수 없습니다. "
                               "기존 창을 확인한 다음 다시 시도해 주세요."));
            qApp->setQuitOnLastWindowClosed(previousQuitPolicy);
            return 3;  // Never create an untracked second PDF window.
        }
    }
    NativeTabs host;
    if (windowRelay) {
        windowRelay->setOpenHandler([&host](const QStringList& newFiles) {
            // Restore and activate immediately, not after a potentially slow
            // PDF load. Never make the window permanently always-on-top.
            if (host.isMinimized()) host.showNormal();
            host.show();
            QWidget* target = QApplication::activeModalWidget();
            if (!target) target = &host;
            target->raise();
            target->activateWindow();
#ifdef Q_OS_WIN
            const HWND hwnd = reinterpret_cast<HWND>(target->winId());
            if (GetForegroundWindow() != hwnd && !SetForegroundWindow(hwnd)) {
                // Respect Windows focus-stealing restrictions; signal the user
                // visibly if foreground activation was denied.
                FLASHWINFO flash = {sizeof(FLASHWINFO), hwnd, FLASHW_TRAY, 3, 0};
                FlashWindowEx(&flash);
            }
#endif
            for (const auto& path : newFiles) host.open(path, "explorer-shell-ipc");
        });
    }
    int opened = 0;
    const QStringList initial = !report.isEmpty() && !restore ? files.mid(0, 1) : files;
    for (const auto& file : initial) if (host.open(file)) ++opened;
    if (!files.isEmpty() && !opened) { qApp->setQuitOnLastWindowClosed(previousQuitPolicy); return 0; }
    host.show();
#ifdef Q_OS_WIN
    const QString auditPath = qEnvironmentVariable("LUNA_UI_AUDIT");
    if (!auditPath.isEmpty()) {
        QTimer::singleShot(3000, &host, [&host, auditPath, files] {
            const bool loaded = files.isEmpty() || integrationWait([&] {
                for (auto* editor : host.findChildren<Editor*>()) {
                    auto* controller = editor->getProgramController();
                    if (!controller->getDocument() || !controller->canClose()) return false;
                }
                return host.documentCount() == files.size();
            }, 30000);
            host.raise(); host.activateWindow(); SetForegroundWindow(reinterpret_cast<HWND>(host.winId()));
            QCoreApplication::processEvents();
            QJsonObject result; bool ok = auditChrome(host, result) && loaded;
            result["documentsLoaded"] = loaded;
            if (auto* editor = host.current(); editor && editor->getProgramController()->getDocument()) {
                auto* bar = host.findChild<QToolBar*>(QStringLiteral("LunaCommonReaderToolbar"));
                auto* action = editor->findChild<QAction*>(QStringLiteral("actionZoom_Out"));
                auto* button = bar->widgetForAction(action);
                const auto before = editor->getProgramController()->getPdfWidget()->getDrawWidgetProxy()->getZoom();
                ok &= button && integrationClick(host, button, button->rect().center()) && integrationWait([&] { return editor->getProgramController()->getPdfWidget()->getDrawWidgetProxy()->getZoom() < before; });
                result["nativeZoomClick"] = ok;
            }
            result["accepted"] = ok;
            host.grab().save(auditPath + ".window.png");
            host.screen()->grabWindow(0).save(auditPath + ".desktop.png");
            QSaveFile output(auditPath); if (output.open(QIODevice::WriteOnly)) { output.write(QJsonDocument(result).toJson()); output.commit(); }
            host.close(); qApp->exit(ok ? 0 : 16);
        });
    }
#endif
    if (!report.isEmpty()) {
#ifdef Q_OS_WIN
        QTimer::singleShot(0, &host, [&] { verifyIntegration(host, files, report, restore); });
#else
        return 2;
#endif
    }
    const int result = qApp->exec();
    qApp->setQuitOnLastWindowClosed(previousQuitPolicy); return result;
}
}
