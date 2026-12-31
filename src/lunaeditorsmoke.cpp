// SPDX-License-Identifier: MIT
// Drives native Editor actions and widget events; no alternate PDF renderer.
#include "lunaeditorsmoke.h"
#include "lunasavedialog.h"
#include "lunalibrary.h"
#include "lunareadertoolbar.h"
#include "pdfeditormainwindow.h"
#include "pdfprogramcontroller.h"
#include "pdfdrawwidget.h"
#include "pdfdrawspacecontroller.h"
#include "pdfcompiler.h"
#include "pdfwidgetannotation.h"
#include "pdfwidgettool.h"
#include "pdftextlayout.h"
#include "pdffont.h"
#include "pdfannotationstyle.h"
#include "pdfpage.h"
#include "pdfundoredomanager.h"

#include <QAction>
#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QDir>
#include <QMouseEvent>
#include <QPainterPath>
#include <QTimer>
#include <QClipboard>
#include <QUrl>
#include <QUrlQuery>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QColorDialog>
#include <QMessageBox>
#include <QMenu>
#include <QSettings>
#include <QStringList>
#include <cmath>
#include <QAbstractButton>
#include <QPushButton>
#include <QSpinBox>
#include <QTextBrowser>
#include <QPlainTextEdit>
#include <QToolBar>
#include <QToolButton>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinterInfo>
#include <QScreen>
#include <QIcon>
#include <functional>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <atomic>
#include <chrono>
#include <thread>
#endif

namespace luna {
namespace {
#ifdef Q_OS_WIN
struct PrintCancellation {
    DWORD process;
    DWORD guiThread;
    HWND owner;
    std::atomic_bool seen{false};
    std::atomic_int ownedDialogs{0};
    std::atomic_int cancelRequests{0};
};

BOOL CALLBACK cancelNativePrintWindow(HWND candidate, LPARAM parameter) {
    auto& state = *reinterpret_cast<PrintCancellation*>(parameter);
    DWORD process = 0;
    const DWORD thread = GetWindowThreadProcessId(candidate, &process);
    if (process != state.process || thread != state.guiThread ||
        candidate == state.owner || !IsWindowVisible(candidate)) return TRUE;
    wchar_t windowClass[32] = {};
    GetClassNameW(candidate, windowClass, 32);
    // The Windows PrintDlgEx title is not guaranteed to equal "Print":
    // printer drivers and system languages can change it. Match the native
    // dialog class AND the disabled LUNA owner instead, never a title.
    if (lstrcmpW(windowClass, L"#32770") != 0) return TRUE;
    bool owned = false;
    for (HWND parent = GetWindow(candidate, GW_OWNER); parent;
         parent = GetWindow(parent, GW_OWNER)) {
        if (parent == state.owner || GetAncestor(parent, GA_ROOT) == state.owner) {
            owned = true;
            break;
        }
    }
    // Qt's native print host may omit the direct owner chain. A disabled
    // main window and matching GUI thread identify its modal child safely.
    if (!owned && IsWindowEnabled(state.owner)) return TRUE;
    ++state.ownedDialogs;
    const HWND cancel = GetDlgItem(candidate, IDCANCEL);
    if (cancel && IsWindowEnabled(cancel)) {
        if (PostMessageW(candidate, WM_COMMAND,
                         MAKEWPARAM(IDCANCEL, BN_CLICKED),
                         reinterpret_cast<LPARAM>(cancel))) {
            ++state.cancelRequests;
            state.seen = true;
        }
    } else if (PostMessageW(candidate, WM_CLOSE, 0, 0)) {
        // WM_CLOSE is cancellation for dialog windows with no IDCANCEL
        // control; NEVER send IDOK/Print or any physical print command.
        ++state.cancelRequests;
        state.seen = true;
    }
    return TRUE;
}
#endif

bool waitFor(const std::function<bool()>& predicate) {
    if (predicate()) return true;
    QEventLoop loop;
    QTimer poll;
    QTimer deadline;
    deadline.setSingleShot(true);
    bool success = false;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (predicate()) { success = true; loop.quit(); }
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start(50);
    deadline.start(5000);
    loop.exec();
    return success;
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void mouse(QWidget* widget, QEvent::Type type, QPoint point,
           Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, QPointF(point), QPointF(widget->mapToGlobal(point)),
                      button, buttons, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

void key(QWidget* widget, int code, Qt::KeyboardModifiers modifiers) {
    widget->window()->activateWindow(); widget->setFocus();
    QCoreApplication::processEvents();
    QKeyEvent press(QEvent::KeyPress, code, modifiers);
    QKeyEvent release(QEvent::KeyRelease, code, modifiers);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}
}

bool verifyResearchRoundTrip(pdfviewer::PDFEditorMainWindow& window,
                             const QString& reportPath, QString& error) {
    if (qEnvironmentVariableIsSet("LUNA_PUBLIC_BIBLIOGRAPHY_PROBE"))
        return verifyBibliographyUi(window, error, reportPath);
    auto fail = [&](const char* message) { error = QString::fromLatin1(message); return false; };
    auto* controller = window.getProgramController();
    auto* pdfWidget = controller->getPdfWidget();
    auto* proxy = pdfWidget->getDrawWidgetProxy();
    auto* widget = pdfWidget->getDrawWidget()->getWidget();
    const QString original = controller->getOriginalFileName();
    const QByteArray originalBytes = readFile(original);
    const QString saved = reportPath + QStringLiteral(".annotated.pdf");
    if (originalBytes.isEmpty() || QFileInfo::exists(saved) || !controller->getDocument() ||
        controller->getDocument()->getCatalog()->getPageCount() != 5) return fail("Unexpected public research fixture");
    auto action = [&](const char* name) { return window.findChild<QAction*>(QString::fromLatin1(name)); };
    auto* select = action("actionSelectText");
    auto* highlight = action("actionCreateTextHighlight");
    auto* saveAs = action("actionSave_As");
    if (!select || !highlight || !saveAs) return fail("Native research actions missing");
    if (auto* focus = action("LunaFocusMode"); focus && !focus->isChecked()) focus->trigger();
    proxy->zoom(1.0); proxy->setPageLayout(pdf::PageLayout::OneColumn);
    auto highlights = [&] {
        int count = 0;
        for (const auto& annotation : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
            if (annotation.annotation->getType() == pdf::AnnotationType::Highlight) ++count;
        return count;
    };
    const int initialHighlights = highlights();
    QJsonArray geometry;
    auto saveGeometry = [&] {
        QSaveFile output(reportPath + QStringLiteral(".geometry.json"));
        if (output.open(QIODevice::WriteOnly)) {
            output.write(QJsonDocument(geometry).toJson()); output.commit();
        }
    };
    for (int sample = 0; sample < 3; ++sample) {
        const int pageIndex = sample == 2 ? 1 : 0;
        proxy->goToPage(pageIndex);
        QPoint start, end;
        QPointF pdfStart, pdfEnd;
        QString expected;
        if (!waitFor([&] {
            if (!window.isEnabled() || !select->isEnabled()) return false;
            pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(pageIndex);
            const auto snapshot = proxy->getSnapshot();
            const auto* page = snapshot.getPageSnapshot(pageIndex);
            if (!page) return false;
            const auto box = controller->getDocument()->getCatalog()->getPage(pageIndex)->getMediaBox();
            for (const auto& block : layout.getTextBlocks()) for (const auto& line : block.getLines()) {
                const auto& chars = line.getCharacters();
                if (chars.size() < 12 || chars.front().fontSize > 14 || chars.front().fontSize < 6) continue;
                const auto first = chars.front().boundingBox.boundingRect().center();
                const auto last = chars.back().boundingBox.boundingRect().center();
                QString text;
                for (const auto& character : chars) text += character.character;
                if (sample == 0 && (last.x() >= box.width() / 2 || first.y() > box.height() * .75)) continue;
                if (sample == 1 && (first.x() < box.width() / 2 || first.y() > box.height() * .75)) continue;
                // The native layout stores painted glyphs. PDF word spacing
                // need not contain a literal space character in that stream.
                if (sample == 2 && !QString(text).remove(QChar(' ')).contains(QStringLiteral("Figure1"))) continue;
                const QPointF from = first - QPointF(1,0);
                const QPointF to = chars[8].boundingBox.boundingRect().center() + QPointF(1,-2);
                pdfStart=from; pdfEnd=to;
                start = page->pageToDeviceMatrix.map(from).toPoint();
                end = page->pageToDeviceMatrix.map(to).toPoint();
                if (!widget->rect().contains(start) || !widget->rect().contains(end)) {
                    if (sample == 2) {
                        proxy->goToPageAndEnsureVisible(pageIndex, QRectF(from, to).normalized().adjusted(-10,-10,10,10));
                        return false;
                    }
                    continue;
                }
                const auto inverse = page->pageToDeviceMatrix.inverted();
                expected = layout.getTextFromSelection(layout.createTextSelection(pageIndex,
                    inverse.map(QPointF(start)), inverse.map(QPointF(end))), pageIndex).simplified();
                if (expected.size() >= 4) return true;
            }
            return false;
        })) { error = QStringLiteral("Public paper column/caption glyphs unavailable: sample %1, page %2").arg(sample).arg(pageIndex); return false; }
        const QPoint initialStart=start, initialEnd=end;
        // Focus-mode dock hiding, zoom and Ctrl+C pump queued Qt layout work.
        // Keep the PDF glyph range, then remap only after the live viewport
        // transform/extent have remained stable across real event-loop polls.
        auto settlePoints = [&] {
            QElapsedTimer stable;
            QTransform observed;
            QSize extent;
            bool seen=false;
            return waitFor([&] {
                const auto snapshot=proxy->getSnapshot();
                const auto* page=snapshot.getPageSnapshot(pageIndex);
                if (!window.isEnabled() || !page) { seen=false; return false; }
                const auto matrix=page->pageToDeviceMatrix;
                if (!seen || matrix!=observed || extent!=widget->size()) {
                    observed=matrix; extent=widget->size(); seen=true; stable.restart();
                    return false;
                }
                start=matrix.map(pdfStart).toPoint(); end=matrix.map(pdfEnd).toPoint();
                return stable.elapsed()>=150 && widget->rect().contains(start) && widget->rect().contains(end);
            });
        };
        if (!settlePoints()) return fail("Public paper viewport did not settle before text selection");
        {
            const auto snapshot=proxy->getSnapshot();
            const auto inverse=snapshot.getPageSnapshot(pageIndex)->pageToDeviceMatrix.inverted();
            pdf::PDFTextLayout layout=proxy->getTextLayoutCompiler()->getTextLayoutLazy(pageIndex);
            expected=layout.getTextFromSelection(layout.createTextSelection(pageIndex,
                inverse.map(QPointF(start)),inverse.map(QPointF(end))),pageIndex).simplified();
        }
        if (expected.size()<4) return fail("Public paper stable glyph range is empty");
        QJsonObject sampleGeometry{{"sample",sample},{"page",pageIndex},
            {"initialStartX",initialStart.x()},{"initialStartY",initialStart.y()},
            {"initialEndX",initialEnd.x()},{"initialEndY",initialEnd.y()},
            {"stableStartX",start.x()},{"stableStartY",start.y()},
            {"stableEndX",end.x()},{"stableEndY",end.y()},
            {"expectedCharacters",expected.size()}};
        geometry.append(sampleGeometry); saveGeometry();
        if (!select->isChecked()) select->trigger();
        mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
        mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
        mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
        if (controller->getToolManager()->getSelectTextTool()->getSelectedText().simplified() != expected)
            return fail("Public paper native column/caption drag selected unexpected text");
        QApplication::clipboard()->clear(); key(widget,Qt::Key_C,Qt::ControlModifier);
        if (!waitFor([&] { return QApplication::clipboard()->text().simplified() == expected; }))
            return fail("Public paper selected text did not copy");
        if (sample < 2) {
            if (!waitFor([&] { return window.isEnabled() && highlight->isEnabled(); }))
                return fail("Public paper highlighter remained disabled");
            highlight->trigger();
            if (!waitFor([&] { return highlight->isChecked() && controller->getToolManager()->getActiveTool(); }))
                return fail("Public paper native highlighter did not activate");
            if (!settlePoints()) return fail("Public paper viewport did not settle before highlight drag");
            sampleGeometry["highlightStartX"]=start.x(); sampleGeometry["highlightStartY"]=start.y();
            sampleGeometry["highlightEndX"]=end.x(); sampleGeometry["highlightEndY"]=end.y();
            mouse(widget,QEvent::MouseMove,start,Qt::NoButton,Qt::NoButton);
            mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
            mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
            mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
            const bool highlighted=waitFor([&] { return highlights() == initialHighlights + sample + 1 && select->isChecked(); });
            sampleGeometry["highlights"]=highlights(); sampleGeometry["expectedHighlights"]=initialHighlights+sample+1;
            sampleGeometry["selectionMode"]=select->isChecked(); sampleGeometry["highlightMode"]=highlight->isChecked();
            sampleGeometry["windowEnabled"]=window.isEnabled();
            geometry[geometry.size()-1]=sampleGeometry; saveGeometry();
            if (!highlighted) {
                error=QStringLiteral("Public paper column highlight failed: sample=%1 actual=%2 expected=%3 select=%4 highlight=%5 enabled=%6")
                    .arg(sample).arg(highlights()).arg(initialHighlights+sample+1)
                    .arg(select->isChecked()).arg(highlight->isChecked()).arg(window.isEnabled());
                return false;
            }
        } else {
            geometry[geometry.size()-1]=sampleGeometry; saveGeometry();
        }
    }
    if (!waitFor([&] { return window.isEnabled() && saveAs->isEnabled(); })) return fail("Public paper save remained busy");
    bool chosen = false;
    QTimer choose;
    QObject::connect(&choose, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            chosen = selectSyntheticCopy(*dialog, saved, error);
            QMetaObject::invokeMethod(dialog, chosen ? "accept" : "reject", Qt::DirectConnection);
        }
    });
    choose.start(30); saveAs->trigger(); choose.stop();
    if (!chosen || !QFileInfo::exists(saved) || readFile(original) != originalBytes)
        return fail("Public paper Save As did not preserve original and produce a copy");
    controller->closeDocument(); controller->openDocument(saved);
    if (!waitFor([&] { return controller->getDocument() && window.isEnabled() && controller->getDocument()->getCatalog()->getPageCount() == 5; }) ||
        highlights() != initialHighlights + 2) return fail("Public paper annotations did not survive native reopen");
    proxy->zoom(.7); proxy->goToPage(0);
    QCoreApplication::processEvents();
    if (!window.grab().save(reportPath + QStringLiteral(".png"))) return fail("Public paper capture failed");
    return true;
}

bool verifyEditorRoundTrip(pdfviewer::PDFEditorMainWindow& window,
                           const QString& reportPath, QString& error) {
    auto fail = [&](const char* message) { error = QString::fromLatin1(message); return false; };
    auto checkpoint = [&](const char* phase) {
        QFile report(reportPath);
        if (report.open(QIODevice::WriteOnly)) report.write(phase);
    };
    checkpoint("Editor phase: native text selection");
    auto* controller = window.getProgramController();
    auto* pdfWidget = controller->getPdfWidget();
    auto* proxy = pdfWidget->getDrawWidgetProxy();
    const QString original = controller->getOriginalFileName();
    const QString saved = reportPath + QStringLiteral(".annotated.pdf");
    const QByteArray originalBytes = readFile(original);
    if (originalBytes.isEmpty() || QFileInfo::exists(saved)) return fail("Unsafe synthetic test paths");
    auto action = [&](const char* name) { return window.findChild<QAction*>(QString::fromLatin1(name)); };
    auto* select = action("actionSelectText");
    auto* selectAll = action("actionSelectTextAll");
    auto* highlight = action("actionCreateTextHighlight");
    auto* note = action("actionStickyNoteComment");
    auto* saveAs = action("actionSave_As");
    if (!select || !selectAll || !highlight || !note || !saveAs || !action("actionSave") ||
        !action("actionBookmarkPage")) return fail("Native Editor actions missing");
    auto* widget = pdfWidget->getDrawWidget()->getWidget();
    auto* toolbar = window.findChild<QToolBar*>(QStringLiteral("mainToolBar"));
    auto click = [&](QAction* a) {
        if (auto* button = qobject_cast<QToolButton*>(toolbar->widgetForAction(a))) button->click();
        else a->trigger();
    };
    checkpoint("Reader phase: Ctrl+O native file open");
    controller->closeDocument();
    bool opened = false;
    QTimer openDialog;
    QObject::connect(&openDialog, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            if (auto* filename = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
                dialog->setDirectory(QFileInfo(original).absolutePath());
                filename->setText(QFileInfo(original).fileName());
                const auto files = dialog->selectedFiles();
                opened = files.size() == 1 && sameExistingFile(files.front(), original);
            }
            QMetaObject::invokeMethod(dialog, opened ? "accept" : "reject", Qt::DirectConnection);
        }
    });
    openDialog.start(50);
    window.activateWindow(); widget->setFocus(); key(widget, Qt::Key_O, Qt::ControlModifier);
    openDialog.stop();
    if (!opened || !waitFor([&] { return controller->getDocument() && controller->getDocument()->getCatalog()->getPageCount() == 2 && select->isChecked(); }))
        return fail("Ctrl+O did not open the two-page PDF in default text-selection mode");
    // Document creation completes before the queued LUNA reading defaults.
    // A small two-page fixture can fit at the temporary fit zoom, so native
    // NavigateNextPage intentionally does nothing while its scrollbar is hidden.
    // Exercise the button only once the actual requested 200% view is usable.
    auto* vertical = pdfWidget->getVerticalScrollbar();
    auto* nextPage = action("actionGoToNextPage");
    if (!waitFor([&] { return window.isEnabled() && nextPage && nextPage->isEnabled() &&
        qAbs(proxy->getZoom() - 2.0) < 0.001 && proxy->getPageLayout() == pdf::PageLayout::OneColumn &&
        vertical->isVisible() && vertical->maximum() > vertical->minimum() && vertical->pageStep() > 0; }))
        return fail("Reopened PDF did not settle into enabled continuous 200% reading view");
    checkpoint("Reader phase: internal PDF TOC links in default text-selection mode");
    for (const QPointF linkPoint : {QPointF(62, 197), QPointF(147, 197)}) {
        proxy->goToPage(0);
        vertical->setValue(vertical->minimum());
        QCoreApplication::processEvents();
        const auto view = proxy->getSnapshot();
        const auto* firstPage = view.getPageSnapshot(0);
        if (!firstPage) return fail("TOC test could not see the first PDF page");
        const QPoint start = firstPage->pageToDeviceMatrix.map(linkPoint).toPoint();
        const QPoint outside = firstPage->pageToDeviceMatrix.map(linkPoint - QPointF(0, 30)).toPoint();
        if (!widget->rect().contains(start) || !widget->rect().contains(outside))
            return fail("TOC link fixture is outside the visible reader");
        const int before = vertical->value();
        mouse(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        mouse(widget, QEvent::MouseMove, outside, Qt::NoButton, Qt::LeftButton);
        mouse(widget, QEvent::MouseButtonRelease, outside, Qt::LeftButton, Qt::NoButton);
        QCoreApplication::processEvents();
        if (vertical->value() != before) return fail("Dragging from a TOC link navigated instead of dragging");
        mouse(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        mouse(widget, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
        if (!waitFor([&] {
            const auto target = proxy->getSnapshot();
            return vertical->value() > before && target.getPageSnapshot(1) != nullptr;
        })) return fail("Plain click on the direct or named PDF TOC link did not navigate");
    }
    proxy->goToPage(0);
    checkpoint("Reader phase: vertical middle-click autoscroll");
    // Middle-click should use the LUNA up/down marker, not PDF4QT's
    // four-direction hand-pan. Escape must cancel without altering PDF data.
    const QPoint middle = widget->rect().center();
    mouse(widget, QEvent::MouseButtonPress, middle, Qt::MiddleButton, Qt::MiddleButton);
    auto* autoscrollMarker = window.findChild<QWidget*>(QStringLiteral("LunaVerticalAutoscrollMarker"));
    if (!autoscrollMarker || !autoscrollMarker->isVisible())
        return fail("Middle click did not show the vertical up/down autoscroll marker");
    mouse(widget, QEvent::MouseButtonRelease, middle, Qt::MiddleButton, Qt::NoButton);
    key(widget, Qt::Key_Escape, Qt::NoModifier);
    if (autoscrollMarker->isVisible()) return fail("Escape did not cancel vertical autoscroll");
    checkpoint("Reader phase: page navigation, zoom and advanced view menu");
    auto* pageNumber = window.findChild<QSpinBox*>(QStringLiteral("pageNumberSpinBox"));
    proxy->goToPage(0);
    if (!pageNumber || !waitFor([&] { return pageNumber->value() == 1; })) return fail("Native page number widget missing");
    const auto firstView = proxy->getSnapshot();
    if (!firstView.getPageSnapshot(0)) return fail("First page not visible before navigation");
    const qreal initialTop = firstView.getPageSnapshot(0)->rect.top();
    const int initialScroll = vertical->value();
    int nextTriggers = 0;
    const auto nextConnection = QObject::connect(nextPage, &QAction::triggered, &window, [&] { ++nextTriggers; });
    click(nextPage);
    QObject::disconnect(nextConnection);
    if (nextTriggers != 1) return fail("Enabled next-page toolbar button did not trigger its native QAction");
    if (!waitFor([&] { const auto view = proxy->getSnapshot(); const auto* page = view.getPageSnapshot(0);
        return vertical->value() > initialScroll && (!page || page->rect.top() < initialTop); })) {
        error = QStringLiteral("Next-page action triggered but viewport did not advance: scroll %1 -> %2, max %3, step %4, zoom %5")
            .arg(initialScroll).arg(vertical->value()).arg(vertical->maximum()).arg(vertical->pageStep()).arg(proxy->getZoom());
        return false;
    }
    click(action("actionGoToPreviousPage"));
    if (!waitFor([&] { return pageNumber->value() == 1; })) return fail("Previous page toolbar action failed");
    // Exercise the actual QSpinBox edit/Return path (PDF4QT connects editingFinished
    // to goToPage). Setting a value and invoking the signal directly is not a
    // faithful user input and can race with page-change UI synchronization.
    pageNumber->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    pageNumber->selectAll();
    auto* pageEditor = pageNumber->findChild<QLineEdit*>();
    if (!pageEditor || !pageNumber->isEnabled())
        return fail("Native page entry editor missing or disabled");
    pageEditor->setText(QStringLiteral("2"));
    const int beforePageEntryScroll = vertical->value();
    int pageEntryCommits = 0;
    const auto pageEntryConnection = QObject::connect(pageNumber, &QSpinBox::editingFinished,
        &window, [&] { ++pageEntryCommits; });
    key(pageNumber, Qt::Key_Return, Qt::NoModifier);
    QObject::disconnect(pageEntryConnection);
    // In continuous layout PDF4QT returns *all* intersecting pages in order.
    // A page-2 jump can legitimately leave a sliver of page 1 visible; its
    // first visible page (and spin-box display) can therefore still be 1.
    // Require actual viewport movement AND page 2 in the viewport instead.
    if (!waitFor([&] {
        const auto pages = pdfWidget->getDrawWidget()->getCurrentPages();
        return pageEntryCommits > 0 &&
               std::find(pages.begin(), pages.end(), pdf::PDFInteger(1)) != pages.end() &&
               vertical->value() > beforePageEntryScroll;
    })) {
        const auto pages = pdfWidget->getDrawWidget()->getCurrentPages();
        QStringList displayed;
        for (const auto page : pages) displayed.append(QString::number(page + 1));
        error = QStringLiteral("Native page entry did not go to page two: commits=%1 spin=%2 visible=%3 scroll=%4 -> %5 max=%6 enabled=%7")
            .arg(pageEntryCommits).arg(pageNumber->value()).arg(displayed.join(QLatin1Char(',')))
            .arg(beforePageEntryScroll).arg(vertical->value()).arg(vertical->maximum())
            .arg(pageNumber->isEnabled());
        return false;
    }
    checkpoint("Reader phase: same-baseline fragments with short advances");
    {
        // Geometry-only independent reproduction: the painted character width
        // is healthy while several stored advances are short at a run break.
        pdf::PDFTextLayout layout;
        QPainterPath outlinePath;
        outlinePath.addRect(QRectF(0, -2, 5, 10));
        const pdf::PDFGlyphOutline outline(outlinePath);
        const auto addRun = [&](const QString& text, qreal x, qreal y, qreal size,
                                int shortBegin, int shortEnd, qreal advance = 5.5) {
            for (qsizetype i = 0; i < text.size(); ++i) {
                pdf::PDFTextCharacterInfo glyph;
                glyph.character = text[i];
                glyph.outline = &outline;
                glyph.fontSize = size;
                glyph.advance = i >= shortBegin && i < shortEnd ? 1.0 : advance;
                glyph.matrix.translate(x + 5.5 * i, y);
                layout.addCharacter(glyph);
            }
        };
        addRun(QStringLiteral("Baseline A "), 20, -100, 10, 9, 11);
        addRun(QStringLiteral("continues."), 83, -100, 10, 0, 2);
        addRun(QStringLiteral("Left next."), 20, -113, 10, 0, 0);
        addRun(QStringLiteral("Right column"), 175, -100, 10, 0, 0);
        addRun(QStringLiteral("Right next."), 175, -113, 10, 0, 0);
        addRun(QStringLiteral("[21]"), 139, -96, 6, 0, 0, 4);
        layout.perform();
        const QPointF from(18, -94), to(163, -99);
        for (const auto& endpoints : {qMakePair(from, to), qMakePair(to, from)}) {
            const auto selection = layout.createTextSelection(0, endpoints.first, endpoints.second);
            if (layout.getTextFromSelection(selection, 0).trimmed() != QStringLiteral("Baseline A continues.[21]"))
                return fail("Adjacent body run did not rejoin without crossing columns");
        }
    }
    checkpoint("Reader phase: equal-Y drag on raised and lowered glyphs");
    {
        pdf::PDFTextLayout layout;
        auto line = [&](const QString& prefix, QChar script, const QString& tail,
                        qreal y, bool raised, qreal x) {
            auto glyphRun = [&](const QString& text, qreal size, qreal baseline, qreal advance) {
                for (QChar ch : text) {
                    QPainterPath path;
                    path.addRect(QRectF(0, -size*.23, advance*.90, size*.96));
                    pdf::PDFGlyphOutline outline(path);
                    pdf::PDFTextCharacterInfo glyph;
                    glyph.character = ch; glyph.outline = &outline;
                    glyph.fontSize = size; glyph.advance = advance;
                    glyph.matrix.translate(x, -baseline);
                    layout.addCharacter(glyph); x += advance;
                }
            };
            glyphRun(prefix, 10, y, 6);
            glyphRun(QString(script), 8.6, y + (raised ? -4 : 3), 3.8);
            glyphRun(tail, 10, y, 6);
        };
        line(QStringLiteral("K"), QChar(u'2'), QStringLiteral(" rate"), 80, true, 40);
        line(QStringLiteral("CF"), QChar(u'3'), QStringLiteral(" bond"), 100, false, 40);
        line(QStringLiteral("right"), QChar(u'5'), QStringLiteral(" sidebar"), 80, true, 160);
        layout.perform();
        const auto copies = [&](QPointF from, QPointF to) {
            const auto marks = layout.createTextSelection(0, from, to);
            return layout.getTextFromSelection(marks, 0).trimmed();
        };
        if (copies({38,-77},{80,-77}) != QStringLiteral("K2 rate") ||
            copies({80,-77},{38,-77}) != QStringLiteral("K2 rate") ||
            copies({38,-97},{84,-97}) != QStringLiteral("CF3 bond") ||
            copies({84,-97},{38,-97}) != QStringLiteral("CF3 bond") ||
            copies({38,-75},{82,-79}) != QStringLiteral("K2 rate") ||
            copies({38,-95},{86,-99}) != QStringLiteral("CF3 bond") ||
            !copies({38,-77},{38,-77}).isEmpty() ||
            !copies({38,-90},{84,-90}).isEmpty())
            return fail("Raised/lowered scripts were lost on horizontal or slanted drag");
    }
    checkpoint("Reader phase: uneven columns keep whitespace endpoints in their own lane");
    for (const bool shortRight : {false, true}) {
        pdf::PDFTextLayout uneven;
        const auto addLine = [&](qreal x, qreal y, const QString& str) {
            QPainterPath shape;
            shape.addRect(QRectF(0, -2, 4.35, 9.5));
            const pdf::PDFGlyphOutline outline(shape);
            for (const QChar ch : str) {
                pdf::PDFTextCharacterInfo glyph;
                glyph.character = ch;
                glyph.outline = &outline;
                glyph.fontSize = 10;
                glyph.advance = 5;
                glyph.matrix.translate(x, -y);
                uneven.addCharacter(glyph);
                x += 5;
            }
        };
        for (int i = 0; i < (shortRight ? 10 : 3); ++i)
            addLine(45, 45 + 14 * i, QStringLiteral("LEFT A%1 left common paragraph words across").arg(i + 1));
        for (int i = 0; i < (shortRight ? 3 : 10); ++i)
            addLine(310, 45 + 14 * i, QStringLiteral("RIGHT A%1 right common paragraph words across").arg(i + 1));
        uneven.perform();
        const auto copy = [&](QPointF a, QPointF b) {
            const auto range = uneven.createTextSelection(0, a, b);
            return uneven.getTextFromSelection(range, 0).simplified();
        };
        const QPointF start(shortRight ? 364 : 99, -45);
        const QPointF blank(shortRight ? 325 : 250, -157);
        const QString local = copy(start, blank);
        const QString shortTag = shortRight ? QStringLiteral("RIGHT A3") : QStringLiteral("LEFT A3");
        const QString otherTag = shortRight ? QStringLiteral("LEFT A") : QStringLiteral("RIGHT A");
        if (!local.contains(shortTag) || !local.endsWith(QStringLiteral("across")) ||
            local.contains(otherTag) || local != copy(blank, start))
            return fail("Whitespace below a short column selected text across the gutter");
        if (!shortRight) {
            const QPointF rightText(350, -145);
            const QString cross = copy(start, rightText);
            if (cross.indexOf(QStringLiteral("LEFT A3")) < 0 ||
                cross.indexOf(QStringLiteral("RIGHT A1")) <= cross.indexOf(QStringLiteral("LEFT A3")) ||
                cross != copy(rightText, start) || cross.contains(QStringLiteral("RIGHT A10")))
                return fail("A real cross-column endpoint did not preserve reading order");
        }
    }
    checkpoint("Reader phase: citation baselines and justified row fragments");
    {
        const auto line = [](pdf::PDFTextLayout& layout, qreal x, qreal y, const QString& text,
                             qreal size=10, qreal advance=5, qreal rise=.75, qreal descent=.20,
                             qreal narrowFrom=1e6, qreal narrowTo=1e6) {
            for (const QChar ch : text) {
                QPainterPath path;
                path.addRect(QRectF(0, -size*descent, advance*.87, size*(rise+descent)));
                const pdf::PDFGlyphOutline outline(path);
                pdf::PDFTextCharacterInfo glyph;
                glyph.character=ch; glyph.outline=&outline; glyph.fontSize=size;
                glyph.advance=(narrowFrom<x && x<narrowTo) ? 1.3 : advance;
                glyph.matrix.translate(x,-y);
                layout.addCharacter(glyph);
                x+=advance;
            }
        };
        const auto copy = [](pdf::PDFTextLayout& layout, QPointF first, QPointF last) {
            const auto range = layout.createTextSelection(0,first,last);
            return layout.getTextFromSelection(range,0).simplified();
        };
        pdf::PDFTextLayout citations;
        line(citations,45,45,QStringLiteral("UPPER LINE with ordinary body paragraph across"));
        line(citations,45,56.6,QStringLiteral("LOWER LINE before citation"));
        line(citations,175,52.1,QStringLiteral("7"),6.666,3.75);
        line(citations,185,56.6,QStringLiteral("tail stays on lower row"));
        line(citations,45,68.2,QStringLiteral("THIRD LINE with ordinary body paragraph across"));
        for (qreal y : {45.,56.6,68.2}) line(citations,365,y,QStringLiteral("OTHER COLUMN has regular body paragraph across"));
        citations.perform();
        const QPointF a(44,-45), b(274,-68);
        const auto selected=copy(citations,a,b);
        if (selected != QStringLiteral("UPPER LINE with ordinary body paragraph across LOWER LINE before citation7 tail stays on lower row THIRD LINE with ordinary body paragraph across") ||
            selected != copy(citations,b,a) ||
            copy(citations,{44,-45},{276,-45}) != QStringLiteral("UPPER LINE with ordinary body paragraph across"))
            return fail("Raised citation welded neighboring body baselines");
        pdf::PDFTextLayout justified;
        for (qreal y : {45.,73.})
            line(justified,45,y,QStringLiteral("REGULAR full length row with paragraph wording across"));
        const QString middle=QStringLiteral("MIDDLE fragment left");
        const qreal offset=45+(middle.size()-1)*5+4.35+7.8;
        line(justified,45,59,middle,10,5,.45,.35,137,167);
        line(justified,offset,59,QStringLiteral("RIGHTSIDE continues here"),10,5,.8,.25,137,167);
        for (qreal y : {45.,59.,73.}) line(justified,365,y,QStringLiteral("OTHER COLUMN regular paragraph"));
        justified.perform();
        const QString justifiedText=copy(justified,{44,-45},{235,-73});
        if (!justifiedText.contains(QStringLiteral("MIDDLE fragment left RIGHTSIDE continues here")) ||
            justifiedText.contains(QStringLiteral("OTHER COLUMN")) ||
            justifiedText!=copy(justified,{235,-73},{44,-45}))
            return fail("A justified same-baseline tail was copied out of row order");
        // The identical 7.8pt gap is a gutter here, not a word space.
        // Every row stops before the gap, so no spanning support exists.
        pdf::PDFTextLayout narrow;
        const qreal boundary=45+(QStringLiteral("LEFT COLUMN 1 abcdefghijklmnopqrstuvw").size()-1)*5+4.35;
        const qreal next=boundary+7.8;
        for(int i=0;i<4;++i) {
            const qreal y=45+14*i;
            line(narrow,45,y,QStringLiteral("LEFT COLUMN %1 abcdefghijklmnopqrstuvw").arg(i+1),10,5,.75,.20,boundary-30,next+30);
            line(narrow,next,y,QStringLiteral("RIGHT COLUMN %1 abcdefghijklmnopqrstuv").arg(i+1),10,5,.75,.20,boundary-30,next+30);
        }
        narrow.perform();
        const auto tight=copy(narrow,{44,-45},{210,-87});
        if (!tight.contains(QStringLiteral("LEFT COLUMN 4")) ||
            tight.contains(QStringLiteral("RIGHT COLUMN")) ||
            tight!=copy(narrow,{210,-87},{44,-45}))
            return fail("Same-baseline fragment recovery crossed a real narrow gutter");
        // Normal glyph advances can make PDF4QT join even a repeated 7.8pt
        // gutter *before* fragment recovery. Ragged right lengths and a 2pt
        // baseline offset are intentional: neither should defeat the split.
        pdf::PDFTextLayout normalGutter;
        QStringList expectedLeft, expectedRight;
        for(int i=0;i<5;++i) {
            const qreal y=45+14*i;
            const QString left=QStringLiteral("LEFT COLUMN %1 abcdefghijklmnopqrstuvw").arg(i+1);
            const QString right=QStringLiteral("RIGHT COLUMN %1 abcdefghijklmnopqrstuv").arg(i+1).chopped((i%3)*4);
            expectedLeft.append(left); expectedRight.append(right);
            line(normalGutter,45,y,left);
            line(normalGutter,next,y+2,right);
        }
        normalGutter.perform();
        const QPointF la(44,-45), lb(boundary-1,-101);
        const QPointF ra(next-.2,-47), rb(next+(expectedRight.back().size()-1)*5+3,-103);
        const auto leftCopy=copy(normalGutter,la,lb);
        const auto rightCopy=copy(normalGutter,ra,rb);
        const QPointF crossEnd(next+12,-61);
        const auto across=copy(normalGutter,la,crossEnd);
        if (leftCopy != expectedLeft.join(' ') || rightCopy != expectedRight.join(' ') ||
            leftCopy!=copy(normalGutter,lb,la) || rightCopy!=copy(normalGutter,rb,ra) ||
            !across.startsWith(expectedLeft.join(' ')) || !across.contains(expectedRight.front()) ||
            across!=copy(normalGutter,crossEnd,la))
            return fail("Native line union swallowed a recurring narrow two-column gutter");
        // A PDF producer may include one ordinary trailing space at the
        // end of every body line; its ink box does not fill the real gutter.
        pdf::PDFTextLayout trailingSpaces;
        QStringList trailingLeft, trailingRight;
        const qreal fs=8.25, av=4.15, pitch=10.75;
        for (int i=0;i<6;++i)
        {
            const QString left=QStringLiteral("LEFT LANE %1 ordinary text with a trailing space").arg(i+1);
            const QString right=QStringLiteral("RIGHT LANE %1 is separate body text").arg(i+1);
            trailingLeft.append(left); trailingRight.append(right);
            const qreal x=40, y=60+i*pitch;
            line(trailingSpaces,x,y,left,fs,av);
            QPainterPath spaceBox; spaceBox.addRect(QRectF(0,-fs*.2,av*.87,fs*.95));
            const pdf::PDFGlyphOutline outline(spaceBox);
            pdf::PDFTextCharacterInfo space; space.character=QChar(' '); space.outline=&outline;
            space.fontSize=fs; space.advance=av*.87+6.8; space.matrix.translate(x+left.size()*av,-y);
            trailingSpaces.addCharacter(space);
            const qreal rightStart=x+left.size()*av+av*.87+6.8;
            line(trailingSpaces,rightStart,y,right,fs,av);
        }
        trailingSpaces.perform();
        const qreal endLeft=40+(trailingLeft.back().size()-1)*av+av*.8;
        const qreal startRight=40+trailingLeft.front().size()*av+av*.87+6.8;
        const qreal endRight=startRight+(trailingRight.back().size()-1)*av+av*.8;
        const QPointF lStart(39,-60), lEnd(endLeft,-(60+5*pitch));
        const QPointF rStart(startRight-.1,-60), rEnd(endRight,-(60+5*pitch));
        if(copy(trailingSpaces,lStart,lEnd)!=trailingLeft.join(' ') ||
           copy(trailingSpaces,rStart,rEnd)!=trailingRight.join(' ') ||
           copy(trailingSpaces,lStart,lEnd)!=copy(trailingSpaces,lEnd,lStart))
            return fail("Trailing encoded whitespace defeated a real repeated blank column gutter");


        // A short heading can interrupt one column while the neighboring
        // column continues. A detected gutter must not vanish in the last
        // two body rows, and a truly spanning heading must stay intact.
        pdf::PDFTextLayout mixedBand;
        QStringList leftBody, rightBody;
        const qreal x1=42, font=8.25, adv=4.15, rowPitch=10.75, y1=60;
        const QString seed=QStringLiteral("LEFT BODY 1 regular paragraph before insertion");
        const qreal x2=x1+seed.size()*adv+adv*.87+6.8;
        auto ordinary=[&](int i) {
            const QString l=QStringLiteral("LEFT BODY %1 regular paragraph before insertion").arg(i+1);
            const QString r=QStringLiteral("RIGHT BODY %1 regular paragraph in other column").arg(i+1);
            const qreal y=y1+i*rowPitch;
            line(mixedBand,x1,y,l,font,adv);
            QPainterPath spaceBox;spaceBox.addRect(QRectF(0,-font*.2,adv*.87,font*.95));
            const pdf::PDFGlyphOutline outline(spaceBox);
            pdf::PDFTextCharacterInfo sp;sp.character=QChar(' ');sp.outline=&outline;
            sp.fontSize=font;sp.advance=adv*.87+6.8;sp.matrix.translate(x1+l.size()*adv,-y);
            mixedBand.addCharacter(sp);
            line(mixedBand,x2,y,r,font,adv);
            leftBody.append(l);rightBody.append(r);
        };
        for(int i=0;i<5;++i) ordinary(i);
        line(mixedBand,x1,y1+5*rowPitch,QStringLiteral("Section heading"),font,adv);
        leftBody.append(QStringLiteral("Section heading"));
        line(mixedBand,x2,y1+5*rowPitch,QStringLiteral("RIGHT BODY 6 continues through heading row"),font,adv);
        rightBody.append(QStringLiteral("RIGHT BODY 6 continues through heading row"));
        for(int i=6;i<8;++i) ordinary(i);
        const QString full=QStringLiteral("A genuinely full width heading crosses both text columns without any physical gutter");
        const qreal fullY=y1+9*rowPitch;
        line(mixedBand,x1,fullY,full,font,adv);
        mixedBand.perform();
        const QPointF endL(x1+(leftBody.back().size()-1)*adv+adv*.8,-(y1+7*rowPitch));
        const QString lower=copy(mixedBand,{x1-.1,-(y1+4*rowPitch)},endL);
        if(lower!=leftBody.mid(4).join(' ') || lower!=copy(mixedBand,endL,{x1-.1,-(y1+4*rowPitch)}))
            return fail("A short one-column heading allowed neighboring body columns to rejoin");
        if(copy(mixedBand,{x1-.1,-fullY},{x1+(full.size()-1)*adv+adv*.8,-fullY})!=full)
            return fail("A spanning heading was split by an inferred gutter");


        pdf::PDFTextLayout intervening;
        const QString leftRow=QStringLiteral("LEFT PARAGRAPH ordinary words and sentence fragments");
        const QString rightRow=QStringLiteral("RIGHT PARAGRAPH independent words and sentences");
        const qreal leftStart=40, rightStart2=leftStart+leftRow.size()*adv+7.5;
        const QString spanning=QStringLiteral("Full width row intentionally joins the two halves into one continuous sentence without a gutter");
        for(int i=0;i<9;++i) {
            const qreal y=60+i*rowPitch;
            if(i==4) line(intervening,leftStart,y,spanning,font,adv);
            else {
                line(intervening,leftStart,y,leftRow,font,adv);
                line(intervening,rightStart2,y,rightRow,font,adv);
            }
        }
        intervening.perform();
        if(copy(intervening,{leftStart-.1,-(60+4*rowPitch)},
                {leftStart+(spanning.size()-1)*adv+adv*.8,-(60+4*rowPitch)})!=spanning)
            return fail("A skipped full-width row must never inherit an adjacent gutter");


        pdf::PDFTextLayout indents;
        QStringList indentLeft,indentRight;
        const QString indentSeed=QStringLiteral("LEFT BODY 1 regular paragraph before indentation");
        const qreal indentX=40+indentSeed.size()*adv+adv*.87+6.8;
        for(int i=0;i<7;++i){
            const qreal y=60+i*rowPitch;
            const QString l=QStringLiteral("LEFT BODY %1 regular paragraph before indentation").arg(i+1).chopped((i%3)*2);
            const QString r=QStringLiteral("RIGHT BODY %1 separate numbered paragraph begins").arg(i+1);
            indentLeft.append(l);indentRight.append(r);
            line(indents,40,y,l,font,adv);
            QPainterPath spaceBox;spaceBox.addRect(QRectF(0,-font*.2,adv*.87,font*.95));
            const pdf::PDFGlyphOutline outline(spaceBox);
            pdf::PDFTextCharacterInfo sp;sp.character=QChar(' ');sp.outline=&outline;
            sp.fontSize=font;sp.advance=adv*.87+6.8;sp.matrix.translate(40+l.size()*adv,-y);
            indents.addCharacter(sp);
            line(indents,indentX+(i%2)*12,y,r,font,adv);
        }
        indents.perform();
        const QPointF il(39,-60),ie(40+(indentLeft.back().size()-1)*adv+adv*.8,-(60+6*rowPitch));
        const QPointF ir(indentX-.1,-60),ire(indentX+(indentRight.back().size()-1)*adv+adv*.8,-(60+6*rowPitch));
        if(copy(indents,il,ie)!=indentLeft.join(' ') || copy(indents,ir,ire)!=indentRight.join(' ') ||
           copy(indents,il,ie)!=copy(indents,ie,il) || copy(indents,ir,ire)!=copy(indents,ire,ir))
            return fail("Indented and ragged body rows must retain a shared physical column gutter");


        // Two separate text bands with a spanning title between them.
        // Source order is coherent within the first band, even when the
        // generic block precedence has other content between these lanes.
        pdf::PDFTextLayout crossFlow;
        QStringList capLeft,capRight;
        const qreal flowX=40,flowR=320,flowY=70,flowPitch=14,flowFont=10,flowAdv=5;
        for(int i=0;i<6;++i){
            capLeft.append(QStringLiteral("CAPTION LEFT %1 ordinary reading text across line").arg(i+1));
            line(crossFlow,flowX,flowY+i*flowPitch,capLeft.back(),flowFont,flowAdv);
        }
        for(int i=0;i<6;++i){
            capRight.append(QStringLiteral("CAPTION RIGHT %1 separate description of figure").arg(i+1));
            line(crossFlow,flowR,flowY+i*flowPitch,capRight.back(),flowFont,flowAdv);
        }
        line(crossFlow,40,180,QStringLiteral("FULL WIDTH HEADING spans both body columns but belongs to section below"),10,5);
        for(int i=0;i<6;++i)line(crossFlow,flowX,210+i*flowPitch,QStringLiteral("BODY LEFT %1 unrelated paragraph in other region").arg(i+1),flowFont,flowAdv);
        for(int i=0;i<6;++i)line(crossFlow,flowR,210+i*flowPitch,QStringLiteral("BODY RIGHT %1 unrelated paragraph in other region").arg(i+1),flowFont,flowAdv);
        crossFlow.perform();
        // Native layout cache must retain source order and copy order
        // while highlight ranges remain sorted by physical pointers.
        pdf::PDFTextLayoutStorage flowCache(1);
        flowCache.setTextLayout(0,crossFlow);
        auto flowLayout=flowCache.getTextLayout(0);
        const QPointF flowStart(flowX+4*flowAdv+.2,-(flowY+4*flowPitch));
        const QPointF flowEnd(flowR+12*flowAdv+3.4,-(flowY+flowPitch));
        const QString expectedFlow=capLeft[4].mid(4)+QStringLiteral(" ")+capLeft[5]+QStringLiteral(" ")+capRight[0]+QStringLiteral(" ")+capRight[1].left(13);
        auto flowSelection=flowLayout.createTextSelection(0,flowStart,flowEnd);
        if(flowSelection.isEmpty() ||
           std::any_of(flowSelection.begin(),flowSelection.end(),[](const auto& item){return item.copyOrdinal==std::numeric_limits<quint32>::max();}) ||
           flowLayout.getTextFromSelection(flowSelection,0).simplified()!=expectedFlow ||
           copy(flowLayout,flowEnd,flowStart)!=expectedFlow)
            return fail("Source-ordered cross-column selection failed across cached caption bands");
        // Row-interleaved and reversed content streams must not override
        // otherwise valid geometry-based column selection.
        for(bool reverseStream:{false,true}){
            pdf::PDFTextLayout stream;
            QStringList left,right;
            for(int i=0;i<5;++i){
                left.append(QStringLiteral("LEFT ROW %1 ordinary paragraph text stays in lane").arg(i+1));
                right.append(QStringLiteral("RIGHT ROW %1 independent paragraph text stays in lane").arg(i+1));
            }
            if(reverseStream){
                for(int i=0;i<5;++i)line(stream,flowR,flowY+i*flowPitch,right[i],flowFont,flowAdv);
                for(int i=0;i<5;++i)line(stream,flowX,flowY+i*flowPitch,left[i],flowFont,flowAdv);
            } else {
                for(int i=0;i<5;++i){
                    line(stream,flowX,flowY+i*flowPitch,left[i],flowFont,flowAdv);
                    line(stream,flowR,flowY+i*flowPitch,right[i],flowFont,flowAdv);
                }
            }
            stream.perform();
            const QPointF a(flowX+.2,-(flowY+3*flowPitch)),b(flowR+12*flowAdv+3.4,-(flowY+flowPitch));
            const auto selection=stream.createTextSelection(0,a,b);
            const QString expected=left[3]+QStringLiteral(" ")+left[4]+QStringLiteral(" ")+right[0]+QStringLiteral(" ")+right[1].left(13);
            if(selection.isEmpty() ||
               std::any_of(selection.begin(),selection.end(),[](const auto& item){return item.copyOrdinal!=std::numeric_limits<quint32>::max();}) ||
               stream.getTextFromSelection(selection,0).simplified()!=expected || copy(stream,b,a)!=expected)
                return fail("Interleaved or reversed source stream displaced geometric column order");
        }

        // Real, explicitly encoded word spaces at an identical x position
        // are not proof of a column, even across five body lines.
        pdf::PDFTextLayout explicitSpaces;
        QStringList expectedRows;
        for(int i=0;i<5;++i) {
            const qreal y=45+14*i;
            const QString left=QStringLiteral("ROW %1 ordinary sentence across a gap").arg(i+1);
            const QString right=QStringLiteral("continues normally on the same row");
            const qreal last=45+(left.size()-1)*5+4.35;
            line(explicitSpaces,45,y,left);
            line(explicitSpaces,last+1.0,y,QStringLiteral(" "),10,5);
            line(explicitSpaces,last+7.8,y,right);
            expectedRows.append(left+QStringLiteral(" ")+right);
        }
        explicitSpaces.perform();
        const auto normal=copy(explicitSpaces,{44,-45},{500,-101});
        if(normal!=expectedRows.join(' ') || normal!=copy(explicitSpaces,{500,-101},{44,-45}))
            return fail("Explicit wide word spaces became false column gutters");

    }
    checkpoint("Reader phase: inline superscript/subscript native selection and copy order");
    // Page 2 contains independently typeset raised (sp3) and lowered (CF3)
    // PDF glyph runs. Ctrl+C must not move '3' to another paragraph.
    {
        const pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(1);
        QString clipEvidence;
        for (const auto& block : layout.getTextBlocks()) {
            for (const auto& line : block.getLines()) {
                for (const auto& glyph : line.getCharacters())
                    if (!glyph.character.isSpace()) clipEvidence += glyph.character;
            }
        }
        if (!clipEvidence.contains(QStringLiteral("Secondsyntheticpage")) ||
            clipEvidence.contains(QStringLiteral("HIDDENCROP")) ||
            clipEvidence.contains(QStringLiteral("HIDDENSPAN")) ||
            !clipEvidence.contains(QStringLiteral("Lefttailtext")))
            return fail("Selectable text escaped the nested PDF crop or the host clip was not restored");
        const auto flows = pdf::PDFTextFlow::createTextFlows(layout, pdf::PDFTextFlow::RemoveSoftHyphen, 1);
        const QString copied = flows.empty() ? QString() : flows.front().getText();
        bool raisedGrouped = false, loweredGrouped = false;
        for (const auto& block : layout.getTextBlocks()) {
            for (const auto& line : block.getLines()) {
                QString glyphs;
                for (const auto& glyph : line.getCharacters()) glyphs.append(glyph.character);
                if (glyphs.contains(QStringLiteral("C(sp3)-H"))) raisedGrouped = true;
                if (glyphs.contains(QStringLiteral("CF3-H"))) loweredGrouped = true;
            }
        }
        if (!raisedGrouped || !loweredGrouped ||
            !copied.contains(QStringLiteral("C(sp3)-H")) ||
            !copied.contains(QStringLiteral("CF3-H")))
            return fail("Native inline superscript/subscript lost same-word selection or Ctrl+C reading order");
    }
    checkpoint("Reader phase: actual drag and Ctrl+C across marked inline citation");
    {
        const QString expected = QStringLiteral("C(sp3)-H");
        auto* color = action("LunaHighlightSwatch2");
        auto* undo = action("actionUndo");
        if (!color || !undo) return fail("Marker or Undo action missing");
        if (!select->isChecked()) select->trigger();
        const auto endpoints = [&](QPoint& first, QPoint& last) {
            const auto view = proxy->getSnapshot();
            const auto* page = view.getPageSnapshot(1);
            if (!page) return false;
            const pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(1);
            for (const auto& block : layout.getTextBlocks()) {
                for (const auto& line : block.getLines()) {
                    const auto& chars = line.getCharacters();
                    QString text;
                    for (const auto& c : chars) text += c.character;
                    if (text != expected) continue;
                    first = page->pageToDeviceMatrix.map(chars.front().boundingBox.boundingRect().center() - QPointF(1.5,0)).toPoint();
                    last = page->pageToDeviceMatrix.map(chars.back().boundingBox.boundingRect().center() + QPointF(1.5,-2)).toPoint();
                    return widget->rect().contains(first) && widget->rect().contains(last);
                }
            }
            return false;
        };
        const auto copy = [&](bool reverse) {
            QPoint first, last;
            if (!waitFor([&] { return endpoints(first, last); })) return false;
            if (reverse) std::swap(first, last);
            QApplication::clipboard()->clear();
            widget->setFocus();
            mouse(widget, QEvent::MouseButtonPress, first, Qt::LeftButton, Qt::LeftButton);
            mouse(widget, QEvent::MouseMove, last, Qt::NoButton, Qt::LeftButton);
            mouse(widget, QEvent::MouseButtonRelease, last, Qt::LeftButton, Qt::NoButton);
            key(widget, Qt::Key_C, Qt::ControlModifier);
            return QApplication::clipboard()->text().trimmed() == expected;
        };
        const auto count = [&] {
            int n = 0;
            for (const auto& a : pdfWidget->getAnnotationManager()->getPageAnnotations(1).annotations)
                if (a.annotation->getType() == pdf::AnnotationType::Highlight) ++n;
            return n;
        };
        if (!copy(false) || !copy(true) || count() != 0)
            return fail("Native clipboard order before mark or two-column exclusion failed");
        checkpoint("Reader phase: right-click selection Copy and Chrome search");
        {
            QPoint first, last;
            if (!endpoints(first, last)) return fail("Right-click fixture is outside the viewport");
            const QPoint at = (first + last) / 2;
            QApplication::clipboard()->clear();
            // Dispatch the same native PDF viewport right button event as
            // a user. Search is inspected without ever opening a website.
            mouse(widget, QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu || menu->objectName() != QStringLiteral("LunaPdfSelectionMenu"))
                return fail("Selected text right-click menu missing");
            auto* menuCopy = menu->findChild<QAction*>(QStringLiteral("LunaPdfSelectionCopy"));
            auto* menuSearch = menu->findChild<QAction*>(QStringLiteral("LunaPdfSelectionChromeSearch"));
            const QUrl url = menuSearch ? menuSearch->data().toUrl() : QUrl();
            if (!menuCopy || !menuSearch || !QApplication::clipboard()->text().isEmpty() ||
                url.scheme() != QStringLiteral("https") || url.host() != QStringLiteral("www.google.com") ||
                url.path() != QStringLiteral("/search") ||
                QUrlQuery(url).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded) != expected)
                return fail("Copy/Search menu did not preserve the selected text or emitted an unintended copy");
            const QPoint copyPoint = menu->actionGeometry(menuCopy).center();
            mouse(menu, QEvent::MouseMove, copyPoint, Qt::NoButton, Qt::NoButton);
            mouse(menu, QEvent::MouseButtonPress, copyPoint, Qt::LeftButton, Qt::LeftButton);
            mouse(menu, QEvent::MouseButtonRelease, copyPoint, Qt::LeftButton, Qt::NoButton);
            if (!waitFor([&] { return QApplication::clipboard()->text().trimmed() == expected; }))
                return fail("Clicking Copy did not copy the selected PDF text");
        }
        color->trigger();
        if (!waitFor([&] { return count() == 1 && select->isChecked(); }))
            return fail("Could not mark native citation fixture");
        if (!copy(false) || !copy(true))
            return fail("Native clipboard order changed over a saved highlight");
        checkpoint("Reader phase: native same-page column transition across a marked line");
        const auto columnCopy = [&](bool crossColumn, bool reverse) {
            const auto view = proxy->getSnapshot();
            const auto* page = view.getPageSnapshot(1);
            if (!page) return false;
            const pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(1);
            QPoint start, end;
            bool gotStart = false, gotEnd = false;
            for (const auto& block : layout.getTextBlocks()) {
                for (const auto& line : block.getLines()) {
                    const auto& chars = line.getCharacters();
                    QString raw;
                    for (const auto& c : chars) raw += c.character;
                    const bool leftStart = raw == expected;
                    // Drawn Helvetica spaces may be reconstructed by the
                    // clipboard rather than returned as native glyphs.
                    raw.remove(QLatin1Char(' '));
                    if ((crossColumn && leftStart) ||
                        (!crossColumn && raw == QStringLiteral("Rightheadtext"))) {
                        const auto beforeFirst = chars.front().boundingBox.boundingRect().center() - QPointF(1.5, 0);
                        start = page->pageToDeviceMatrix.map(beforeFirst).toPoint();
                        gotStart = true;
                    }
                    if (raw == QStringLiteral("RIGHTCOLUMN")) {
                        const auto afterT = chars[4].boundingBox.boundingRect().center() + QPointF(1.5, 0);
                        end = page->pageToDeviceMatrix.map(afterT).toPoint();
                        gotEnd = true;
                    }
                }
            }
            if (!gotStart || !gotEnd || !widget->rect().contains(start) || !widget->rect().contains(end))
                return false;
            if (reverse) std::swap(start, end);
            QApplication::clipboard()->clear();
            widget->setFocus();
            mouse(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            mouse(widget, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
            mouse(widget, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
            key(widget, Qt::Key_C, Qt::ControlModifier);
            const QString wanted = crossColumn ?
                QStringLiteral("C(sp3)-H CF3-H Left tail text Right head text RIGHT") :
                QStringLiteral("Right head text RIGHT");
            const QString copied = QApplication::clipboard()->text().simplified();
            if (copied != wanted) qWarning() << "Synthetic two-column clipboard:" << copied << "expected:" << wanted;
            return copied == wanted;
        };
        if (!columnCopy(true, false) || !columnCopy(true, true))
            return fail("Cross-column Ctrl+C lost intervening left/right lines or selected beyond the endpoint");
        checkpoint("Reader phase: native right-column-only drag excludes the marked left column");
        if (!columnCopy(false, false) || !columnCopy(false, true))
            return fail("Right-column-only Ctrl+C selected left-column text or lost right-column text");
        undo->trigger();
        if (!waitFor([&] { return count() == 0; })) return fail("Could not undo fixture highlight");
    }
    pageNumber->setValue(1); QMetaObject::invokeMethod(pageNumber,"editingFinished",Qt::DirectConnection);
    if (!waitFor([&] { const auto pages = pdfWidget->getDrawWidget()->getCurrentPages(); return !pages.empty() && pages.front() == 0; })) return fail("Native page entry did not return to page one");
    const double zoom = proxy->getZoom();
    click(action("actionZoom_Out"));
    if (proxy->getZoom() >= zoom) return fail("Zoom out toolbar action failed");
    const double smaller = proxy->getZoom();
    click(action("actionZoom_In"));
    if (proxy->getZoom() <= smaller) return fail("Zoom in toolbar action failed");
    action("actionPageLayoutTwoPages")->trigger();
    if (proxy->getPageLayout() != pdf::PageLayout::TwoPagesLeft && proxy->getPageLayout() != pdf::PageLayout::TwoPagesRight)
        return fail("Advanced two-page menu action disconnected");
    action("actionPageLayoutContinuous")->trigger();
    proxy->goToPage(0); proxy->zoom(1.0);
    if (proxy->getPageLayout() != pdf::PageLayout::OneColumn) return fail("Continuous menu action disconnected");

    checkpoint("Reader phase: cross-page drag and clipboard in both page layouts");
    const QString firstPageLine = QStringLiteral("LUNA synthetic smoke test");
    const QString secondPageLine = QStringLiteral("Second synthetic page");
    const QString crossPageText = firstPageLine + QStringLiteral("\n\n") + secondPageLine;
    QStringList fixtureLines[2];
    auto glyphCenter = [&](pdf::PDFInteger pageIndex, const QString& expected, bool atEnd) {
        const pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(pageIndex);
        for (const auto& block : layout.getTextBlocks()) {
            for (const auto& line : block.getLines()) {
                const auto& characters = line.getCharacters();
                QString text;
                for (const auto& character : characters) text += character.character;
                fixtureLines[static_cast<size_t>(pageIndex)] << QStringLiteral("[%1]").arg(text.left(50));
                // Raw glyph lines in the Helvetica fixture omit drawn
                // whitespace; PDFTextFlow reconstructs it for the clipboard.
                // Only locate glyph geometry here; still compare the complete
                // clipboard payload with exact spaces and page separators.
                QString expectedGlyphs = expected;
                text.remove(QLatin1Char(' '));
                expectedGlyphs.remove(QLatin1Char(' '));
                if (text != expectedGlyphs) continue;
                const auto& endpoint = atEnd ? characters.back() : characters.front();
                return endpoint.boundingBox.boundingRect().center();
            }
        }
        return QPointF();
    };
    const QPointF firstGlyph = glyphCenter(0, firstPageLine, false);
    const QPointF lastGlyph = glyphCenter(1, secondPageLine, true);
    if (firstGlyph.isNull() || lastGlyph.isNull()) {
        // This native smoke opens only its generated public two-page PDF.
        // Expose bounded observed glyph runs without changing any assertion.
        error = QStringLiteral("Cross-page fixture glyphs missing (first %1: %2; second %3: %4)")
            .arg(firstGlyph.isNull() ? QStringLiteral("missing") : QStringLiteral("found"),
                 fixtureLines[0].join(QStringLiteral("|")).left(85),
                 lastGlyph.isNull() ? QStringLiteral("missing") : QStringLiteral("found"),
                 fixtureLines[1].join(QStringLiteral("|")).left(85));
        return false;
    }
    // Compare the text range at the precise PDF endpoint with the same
    // range after the widget's integer-device-point hit test. This runs
    // only on the native smoke's generated public PDF.
    auto describeTerminal = [&](QPointF target) {
        const pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(1);
        const auto& blocks = layout.getTextBlocks();
        pdf::PDFCharacterPointer hit;
        qreal distance = 1e12, alternate = 1e12;
        QChar glyph, neighbor;
        for (size_t bi = 0; bi < blocks.size(); ++bi) {
            const auto& lines = blocks[bi].getLines();
            for (size_t li = 0; li < lines.size(); ++li) {
                const auto& chars = lines[li].getCharacters();
                for (size_t ci = 0; ci < chars.size(); ++ci) {
                    const QPointF delta = chars[ci].boundingBox.boundingRect().center() - target;
                    const qreal d = QPointF::dotProduct(delta, delta);
                    if (d < distance) {
                        alternate = distance; neighbor = glyph;
                        distance = d; glyph = chars[ci].character;
                        hit = {1, bi, li, ci};
                    } else if (d < alternate) {
                        alternate = d; neighbor = chars[ci].character;
                    }
                }
            }
        }
        pdf::PDFTextSelection range;
        if (hit.isValid()) {
            const pdf::PDFCharacterPointer begin{1, 0, 0, 0};
            range.addItems({pdf::PDFTextSelectionItem(begin, hit)}, Qt::yellow);
            range.build();
        }
        return QStringLiteral("%1:%2/%3/%4 d2=%5 next=%6:%7 text=[%8]")
            .arg(glyph).arg(qulonglong(hit.blockIndex)).arg(qulonglong(hit.lineIndex))
            .arg(qulonglong(hit.characterIndex)).arg(distance, 0, 'f', 2)
            .arg(neighbor).arg(alternate, 0, 'f', 2)
            .arg(layout.getTextFromSelection(range, 1).left(45));
    };
    auto crossPageCopy = [&](bool reverse) {
        QApplication::clipboard()->clear();
        widget->setFocus();
        // Focus activation and the previous real copy may settle the layout.
        // Resolve current viewport points separately for each drag direction.
        QPoint from, to;
        if (!waitFor([&] {
            const auto snapshot = proxy->getSnapshot();
            const auto* first = snapshot.getPageSnapshot(0);
            const auto* second = snapshot.getPageSnapshot(1);
            if (!first || !second) return false;
            from = first->pageToDeviceMatrix.map(firstGlyph).toPoint();
            to = second->pageToDeviceMatrix.map(lastGlyph).toPoint();
            return widget->rect().contains(from) && widget->rect().contains(to);
        })) return fail("Cross-page fixture endpoints are outside the reader");
        const QPoint start = reverse ? to : from;
        const QPoint end = reverse ? from : to;
        mouse(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        mouse(widget, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
        mouse(widget, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
        key(widget, Qt::Key_C, Qt::ControlModifier);
        const QString copied = QApplication::clipboard()->text().trimmed();
        if (copied == crossPageText) return true;
        QPointF hitPoint;
        const auto terminalPage = proxy->getPageUnderPoint(reverse ? start : end, &hitPoint);
        const auto selected = controller->getToolManager()->getSelectTextTool()->getSelectedText({1});
        error = QStringLiteral("Cross-page %1 clipboard=[%2] selected p2=[%3] page=%4 drift=%5 exact %6 mapped %7")
            .arg(reverse ? QStringLiteral("reverse") : QStringLiteral("forward"),
                 QString(copied).replace(QLatin1Char('\n'), QStringLiteral("<LF>")).left(105),
                 selected.left(36))
            .arg(terminalPage).arg(QLineF(lastGlyph, hitPoint).length(), 0, 'f', 2)
            .arg(describeTerminal(lastGlyph), describeTerminal(hitPoint));
        return false;
    };
    for (const auto mode : {pdf::PageLayout::OneColumn, pdf::PageLayout::TwoPagesLeft}) {
        proxy->setPageLayout(mode);
        proxy->zoom(0.70);
        proxy->goToPage(0);
        if (!crossPageCopy(false) || !crossPageCopy(true)) {
            error.prepend(mode == pdf::PageLayout::OneColumn ? QStringLiteral("Continuous: ")
                                                            : QStringLiteral("Two-page: "));
            return false;
        }
    }
    proxy->setPageLayout(pdf::PageLayout::OneColumn);
    proxy->zoom(1.0);
    proxy->goToPage(0);

    checkpoint("Reader phase: Ctrl+F native PDF text search");
    widget->setFocus(); key(widget, Qt::Key_F, Qt::ControlModifier);
    QPointer<QDialog> findDialog;
    for (auto* dialog : window.findChildren<QDialog*>())
        if (dialog->isVisible() && dialog->inherits("pdf::PDFFindTextToolDialog")) findDialog = dialog;
    if (!findDialog) return fail("Ctrl+F did not open native PDF search");
    auto* findText = findDialog->findChild<QLineEdit*>();
    if (!findText) return fail("Native search input missing");
    findText->setText(QStringLiteral("smoke"));
    QMetaObject::invokeMethod(findText, "editingFinished", Qt::DirectConnection);
    if (!waitFor([&] { return findDialog && findDialog->windowTitle().contains(QStringLiteral("1/1")); })) return fail("Native PDF search did not find synthetic text");
    findDialog->reject();
    if (!select->isChecked()) select->trigger();

    auto annotations = [&](pdf::AnnotationType type) {
        int count = 0;
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
            if (item.annotation->getType() == type) ++count;
        return count;
    };
    if (annotations(pdf::AnnotationType::Highlight) || annotations(pdf::AnnotationType::Text))
        return fail("Synthetic input already has annotations");
    if (!select->isChecked()) select->trigger();
    if (!waitFor([&] {
        selectAll->trigger();
        return controller->getToolManager()->getSelectTextTool()->getSelectedText().contains(
            QStringLiteral("LUNA synthetic smoke test"));
    }))
        return fail("Native text selection did not select synthetic text");

    // Use the native glyph geometry rather than guessed font metrics. The
    // upstream selector intersects a rectangle with text blocks, so an exactly
    // horizontal zero-height test drag selects nothing (QRectF::intersects).
    pdf::PDFTextLayout textLayout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(0);
    if (textLayout.getTextBlocks().empty() || textLayout.getTextBlocks().front().getLines().empty())
        return fail("Synthetic native text layout has no lines");
    const auto& characters = textLayout.getTextBlocks().front().getLines().front().getCharacters();
    if (characters.size() < 8) return fail("Synthetic native text layout is incomplete");
    QPointF pageStart = characters.front().boundingBox.boundingRect().center() - QPointF(1, 0);
    QPointF pageEnd = characters[7].boundingBox.boundingRect().center() + QPointF(1, -2);
    if (textLayout.createTextSelection(0, pageStart, pageEnd).isEmpty())
        return fail("Synthetic drag rectangle does not intersect native glyphs");

    auto points = [&](QPoint& first, QPoint& last, QPoint& notePosition) {
        const auto snapshot = proxy->getSnapshot();
        const auto* page = snapshot.getPageSnapshot(0);
        if (!page) return false;
        first = page->pageToDeviceMatrix.map(pageStart).toPoint();
        last = page->pageToDeviceMatrix.map(pageEnd).toPoint();
        notePosition = page->pageToDeviceMatrix.map(QPointF(150,195)).toPoint();
        return widget->rect().contains(first) && widget->rect().contains(last) && widget->rect().contains(notePosition);
    };
    QPoint start, end, notePoint;
    if (!waitFor([&] { return points(start,end,notePoint); })) return fail("Synthetic text points outside viewport");
    checkpoint("Reader phase: native drag selection and Ctrl+C");
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
    const QString selectedText = controller->getToolManager()->getSelectTextTool()->getSelectedText();
    if (!selectedText.contains(QStringLiteral("LUNA"))) return fail("Native text drag selection failed");
    QApplication::clipboard()->clear(); widget->setFocus(); key(widget, Qt::Key_C, Qt::ControlModifier);
    if (!waitFor([&] { return QApplication::clipboard()->text() == selectedText; })) return fail("Ctrl+C did not copy selected PDF text");

    // Required interaction: drag to select text, click the chosen marker,
    // commit one highlight, and stay in native SelectText mode.
    checkpoint("Reader phase: eight one-click highlight pens and recolor");
    auto* lunaErase = action("LunaEraseSelected");
    auto* lunaTextBox = action("LunaFreeTextBox");
    if (!lunaErase || !lunaTextBox || !lunaTextBox->isCheckable() ||
        action("LunaHighlightSelected"))
        return fail("Separate highlight action still present or LUNA reader tools missing");
    auto* palette = window.findChild<QMenu*>(QStringLiteral("LunaHighlightPalette"));
    if (!palette) return fail("LUNA highlight palette missing from native Tools menu");
    const auto choices = palette->actions();
    const QStringList expectedColors = {
        QStringLiteral("#FFE049"), QStringLiteral("#A3E6A4"),
        QStringLiteral("#FFB3CF"), QStringLiteral("#9FCAFF"),
        QStringLiteral("#FFC58A"), QStringLiteral("#C7B2FF"),
        QStringLiteral("#A3E8DF"), QStringLiteral("#CED4DE")
    };
    if (choices.size() < expectedColors.size() + 2)
        return fail("Eight highlight colors and custom palette entry missing");
    auto* readerBar = window.findChild<QToolBar*>(QStringLiteral("mainToolBar"));
    if (!readerBar) return fail("Native reader toolbar not found");
    const auto toolbarActions = readerBar->actions();
    const int printPos = toolbarActions.indexOf(action("actionPrint"));
    const int erasePos = toolbarActions.indexOf(lunaErase);
    if (printPos < 0 || erasePos != printPos + 2 ||
        !toolbarActions[printPos + 1]->isSeparator())
        return fail("Print / eraser / eight colored marker order regressed");
    for (int i = 1; i <= 8; ++i) {
        auto* marker = action(QStringLiteral("LunaHighlightSwatch%1").arg(i).toLatin1().constData());
        if (!marker || marker->isCheckable() ||
            toolbarActions.indexOf(marker) != erasePos + i)
            return fail("Eight one-shot marker icons are missing or out of order");
    }
    const QString settingKey = QStringLiteral("annotations/highlightColor");
    const QVariant previousColor = QSettings().value(settingKey);
    // Clear the earlier Ctrl+C selection to verify a bare color click cannot
    // create an annotation or arm the next drag.
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,start,Qt::LeftButton,Qt::NoButton);
    for (qsizetype i = 0; i < expectedColors.size(); ++i) {
        choices[i]->trigger();
        if (!select->isChecked() ||
            QSettings().value(settingKey).toString().compare(expectedColors[i], Qt::CaseInsensitive))
            return fail("Color menu did not preserve native text selection and preference");
        auto* marker = action(QStringLiteral("LunaHighlightSwatch%1").arg(i + 1).toLatin1().constData());
        if (!marker || marker->isChecked() || annotations(pdf::AnnotationType::Highlight) != 0)
            return fail("Color click without selection armed a marker or modified PDF");
    }
    action("LunaHighlightSwatch5")->trigger();
    if (!select->isChecked() ||
        QSettings().value(settingKey).toString().compare(QStringLiteral("#FFC58A"), Qt::CaseInsensitive) ||
        action("LunaHighlightSwatch5")->isChecked())
        return fail("Inline marker click without selection changed tool mode");

    // Select -> color click -> annotation -> SelectText, exactly once.
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
    choices[1]->trigger(); // green
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 1 && select->isChecked(); }))
        return fail("Selection-then-color did not write native highlight and return to SelectText");
    bool greenWritten = false;
    bool matchingOpacity = false;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
        const auto components = item.annotation->getColor();
        greenWritten = components.size() >= 3 &&
            std::abs(components[0] - 163.0 / 255.0) < 0.02 &&
            std::abs(components[1] - 230.0 / 255.0) < 0.02 &&
            std::abs(components[2] - 164.0 / 255.0) < 0.02;
        // The PDF appearance stream paints filled highlight paths. Prior
        // versions wrote /CA=0.36 but omitted /ca, so the unsaved highlight
        // looked fully saturated while the reopened annotation looked pale.
        matchingOpacity = std::abs(item.annotation->getStrokeOpacity() - 0.36) < 0.001 &&
            std::abs(item.annotation->getFillOpacity() - 0.36) < 0.001;
    }
    if (!greenWritten) return fail("Drag highlight color not written to native PDF annotation");
    if (!matchingOpacity) return fail("Native highlight fill opacity must match its saved appearance");
    QRectF initialGreenBounds;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
        const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
        if (ann) initialGreenBounds = ann->getHiglightArea().getPath().boundingRect().normalized();
    }
    if (!initialGreenBounds.isValid()) return fail("Initial native highlight had no saved geometry");
    // A passive highlight stays hittable for editing/deleting, but must not
    // open an Info tooltip or invalidate its cached appearance on mouse move.
    checkpoint("Reader phase: quiet native highlight hover");
    {
        auto* manager = pdfWidget->getAnnotationManager();
        const auto hoverView = proxy->getSnapshot();
        const auto* hoverPage = hoverView.getPageSnapshot(0);
        if (!hoverPage) return fail("Highlight page missing for hover test");
        const QPoint onHighlight = hoverPage->pageToDeviceMatrix.map(initialGreenBounds.center()).toPoint();
        const QPoint offHighlight = hoverPage->pageToDeviceMatrix.map(QPointF(30,30)).toPoint();
        for (int i = 0; i < 240; ++i) {
            const bool on = (i % 2 == 0);
            const QPoint point = on ? onHighlight : offHighlight;
            QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(widget->mapToGlobal(point)),
                Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            int repaintRequests = 0;
            const auto repaint = QObject::connect(proxy, &pdf::PDFDrawWidgetProxy::repaintNeeded,
                widget, [&] { ++repaintRequests; });
            manager->mouseMoveEvent(widget, &move);
            QObject::disconnect(repaint);
            if (repaintRequests != 0) return fail("Passive highlight hover requested a PDF repaint");
            if (!manager->getTooltip().isEmpty()) return fail("Highlight opened hover Info");
            const auto& pageAnnotations = manager->getPageAnnotations(0).annotations;
            const auto hit = std::find_if(pageAnnotations.begin(), pageAnnotations.end(), [](const auto& item) {
                return item.annotation->getType() == pdf::AnnotationType::Highlight;
            });
            if (hit == pageAnnotations.end() || hit->isHovered != on ||
                hit->appearance != pdf::PDFAppeareanceStreams::Appearance::Normal)
                return fail("Highlight hover changed appearance or lost edit targeting");
        }
    }
    auto originalGreenRestored = [&]() {
        if (annotations(pdf::AnnotationType::Highlight) != 1) return false;
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
            if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
            const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
            if (!ann) return false;
            const QRectF now = ann->getHiglightArea().getPath().boundingRect().normalized();
            const auto rgb = ann->getColor();
            return rgb.size() >= 3 && qAbs(rgb[1] - 230.0/255.0) < 0.02 &&
                qAbs(now.left() - initialGreenBounds.left()) < 0.12 &&
                qAbs(now.right() - initialGreenBounds.right()) < 0.12 &&
                qAbs(now.top() - initialGreenBounds.top()) < 0.12 &&
                qAbs(now.bottom() - initialGreenBounds.bottom()) < 0.12;
        }
        return false;
    };
    // Same-color re-application must not stack transparency.
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
    choices[1]->trigger();
    QCoreApplication::processEvents();
    if (annotations(pdf::AnnotationType::Highlight) != 1)
        return fail("Repeated same-color marker duplicated existing annotation");

    // Partially repaint the center, retaining the first and last green words
    // from the original note. Then undo once to restore exact old color.
    checkpoint("Reader phase: recolor only selected overlap, preserve outer segments");
    if (characters.size() < 13) return fail("Synthetic text too short for recolor regression");
    const auto snapshot = proxy->getSnapshot();
    const auto* selectedPage = snapshot.getPageSnapshot(0);
    if (!selectedPage) return fail("Recolor test page not visible");
    const QPoint middleStart = selectedPage->pageToDeviceMatrix.map(
        characters[2].boundingBox.boundingRect().center() - QPointF(1, 0)).toPoint();
    const QPoint middleEnd = selectedPage->pageToDeviceMatrix.map(
        characters[5].boundingBox.boundingRect().center() + QPointF(1, -2)).toPoint();
    if (!widget->rect().contains(middleStart) || !widget->rect().contains(middleEnd))
        return fail("Recolor regression glyphs outside viewport");
    mouse(widget,QEvent::MouseButtonPress,middleStart,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,middleEnd,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,middleEnd,Qt::LeftButton,Qt::NoButton);
    choices[2]->trigger(); // pink
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 2; }))
        return fail("Partly overlapping recolor failed to retain old and new colors");
    bool oldColorStillPresent = false, pinkPresent = false;
    QPainterPath oldPath, newPath;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
        const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
        if (!ann) return fail("Recolor geometry missing");
        const auto rgb = ann->getColor();
        if (rgb.size() < 3) continue;
        if (qAbs(rgb[1] - 230.0/255.0) < 0.02) {
            oldColorStillPresent = true; oldPath = ann->getHiglightArea().getPath();
        }
        if (qAbs(rgb[0] - 255.0/255.0) < 0.02 && qAbs(rgb[1] - 179.0/255.0) < 0.02) {
            pinkPresent = true; newPath = ann->getHiglightArea().getPath();
        }
    }
    if (!oldColorStillPresent || !pinkPresent || oldPath.intersects(newPath))
        return fail("Recolor lost unselected old color or stacked alpha on new color");
    action("actionUndo")->trigger();
    if (!waitFor(originalGreenRestored))
        return fail("Recolor Undo changed original saved highlight color or QuadPoints");
    // Dragging existing and previously uncolored text must repaint the full
    // selected range in new color, not silently skip the overlap.
    const QPoint extendedEnd = selectedPage->pageToDeviceMatrix.map(
        characters[12].boundingBox.boundingRect().center() + QPointF(1, -2)).toPoint();
    if (!widget->rect().contains(extendedEnd)) return fail("Expanded recolor endpoint offscreen");
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,extendedEnd,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,extendedEnd,Qt::LeftButton,Qt::NoButton);
    choices[2]->trigger();
    // Number of annotations was ONE before the drag and can be ONE after
    // the asynchronous replacement. Waiting only for count==1 returned
    // immediately and pressed Undo before the pending event-loop callback
    // had saved pink, corrupting the subsequent test's state.
    checkpoint("Reader phase: expanded recolor waits for committed pink geometry");
    auto expandedPinkCommitted = [&]() {
        if (annotations(pdf::AnnotationType::Highlight) != 1) return false;
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
            if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
            const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
            if (!ann) return false;
            const auto rgb = ann->getColor();
            const QRectF bounds = ann->getHiglightArea().getPath().boundingRect().normalized();
            return rgb.size() >= 3 &&
                qAbs(rgb[0] - 1.0) < 0.02 &&
                qAbs(rgb[1] - 179.0 / 255.0) < 0.02 &&
                qAbs(rgb[2] - 207.0 / 255.0) < 0.02 &&
                bounds.isValid() &&
                bounds.right() > initialGreenBounds.right() + 2.0 &&
                bounds.left() <= initialGreenBounds.left() + 2.0;
        }
        return false;
    };
    if (!waitFor(expandedPinkCommitted))
        return fail("Expanded marker did not commit pink geometry beyond original green coverage");
    action("actionUndo")->trigger();
    if (!waitFor(originalGreenRestored))
        return fail("Expanded recolor Undo changed original highlight geometry");

    // The eraser also acts on an already selected range, once per click.
    key(widget, Qt::Key_Escape, Qt::NoModifier);
    if (lunaErase->isCheckable()) return fail("Eraser incorrectly remains a drag mode");
    checkpoint("Reader phase: eraser removes only chosen glyph range");
    mouse(widget,QEvent::MouseButtonPress,middleStart,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,middleEnd,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,middleEnd,Qt::LeftButton,Qt::NoButton);
    click(lunaErase);
    if (!select->isChecked()) return fail("Eraser click did not return to SelectText");
    if (!waitFor([&] {
        if (annotations(pdf::AnnotationType::Highlight) != 1) return false;
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
            if (item.annotation->getType() == pdf::AnnotationType::Highlight) {
                const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
                return ann && ann->getHiglightArea().getQuadrilaterals().size() >= 2;
            }
        return false;
    })) return fail("Eraser removed nonselected words from same highlight");
    action("actionUndo")->trigger();
    if (!waitFor(originalGreenRestored))
        return fail("Partial eraser Undo did not restore original QuadPoints and color");
    // Earlier recolor/Undo operations can leave an annotation spanning
    // MORE glyphs than the first 0..7 test drag. Selecting only those first
    // glyphs must preserve the uncovered suffix, not delete it. For the
    // *whole-mark* erase check, derive the drag from the actual saved
    // QuadPoints rather than assuming an old synthetic click endpoint.
    QRectF markedBeforeErase;
    int firstMarkedGlyph = -1, lastMarkedGlyph = -1;
    bool originalGreen = false;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
        const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
        if (!ann) continue;
        markedBeforeErase = ann->getHiglightArea().getPath().boundingRect().normalized();
        const auto rgb = ann->getColor();
        originalGreen = rgb.size() >= 3 &&
            qAbs(rgb[0] - 163.0/255.0) < 0.02 &&
            qAbs(rgb[1] - 230.0/255.0) < 0.02 &&
            qAbs(rgb[2] - 164.0/255.0) < 0.02;
    }
    if (!originalGreen || !markedBeforeErase.isValid())
        return fail("Recolor/Undo did not restore original green highlight before erase");
    for (qsizetype i = 0; i < characters.size(); ++i) {
        const QRectF glyph = characters[i].boundingBox.boundingRect().normalized();
        const QRectF hit = glyph.intersected(markedBeforeErase);
        if (glyph.width() < 1 || glyph.height() < 1 ||
            hit.width() < glyph.width() * 0.45 ||
            hit.height() < glyph.height() * 0.40) continue;
        if (firstMarkedGlyph < 0) firstMarkedGlyph = int(i);
        lastMarkedGlyph = int(i);
    }
    if (firstMarkedGlyph < 0 || lastMarkedGlyph < 0 || firstMarkedGlyph >= lastMarkedGlyph)
        return fail("Could not find original saved highlight glyph range");
    const auto freshSnapshot = proxy->getSnapshot();
    const auto* pageForErase = freshSnapshot.getPageSnapshot(0);
    if (!pageForErase) return fail("Whole-annotation erase page not visible");
    const QPoint wholeStart = pageForErase->pageToDeviceMatrix.map(
        characters[firstMarkedGlyph].boundingBox.boundingRect().center() - QPointF(1, 0)).toPoint();
    const QPoint wholeEnd = pageForErase->pageToDeviceMatrix.map(
        characters[lastMarkedGlyph].boundingBox.boundingRect().center() + QPointF(1, -2)).toPoint();
    if (!widget->rect().contains(wholeStart) || !widget->rect().contains(wholeEnd))
        return fail("Whole-annotation erase glyph range outside viewport");
    mouse(widget,QEvent::MouseButtonPress,wholeStart,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,wholeEnd,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,wholeEnd,Qt::LeftButton,Qt::NoButton);
    click(lunaErase);
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 0 && select->isChecked(); })) {
        // Report real geometry and tool mode in the exact CI failure rather
        // than repeating an ambiguous error across repeated Windows builds.
        QStringList residues;
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
            if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
            const auto* ann = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
            if (!ann) continue;
            for (const auto& quad : ann->getHiglightArea().getQuadrilaterals()) {
                QPolygonF poly;
                for (const auto& point : quad) poly << point;
                const QRectF remaining = poly.boundingRect().normalized();
                residues << QStringLiteral("[%1,%2 to %3,%4]").arg(remaining.left(), 0, 'f', 2)
                    .arg(remaining.top(), 0, 'f', 2).arg(remaining.right(), 0, 'f', 2)
                    .arg(remaining.bottom(), 0, 'f', 2);
            }
        }
        error = QStringLiteral("Selection-then-click eraser did not remove previous highlight: count=%1 active=%2 select=%3 selectedChars=%4 remnants=%5 firstGlyph=%6 lastGlyph=%7 originalBounds=%8,%9..%10,%11")
            .arg(annotations(pdf::AnnotationType::Highlight))
            .arg(lunaErase->isChecked()).arg(select->isChecked())
            .arg(controller->getToolManager()->getSelectTextTool()->getSelectedText().size())
            .arg(residues.join(QStringLiteral("; ")))
            .arg(firstMarkedGlyph).arg(lastMarkedGlyph)
            .arg(markedBeforeErase.left(), 0, 'f', 2).arg(markedBeforeErase.top(), 0, 'f', 2)
            .arg(markedBeforeErase.right(), 0, 'f', 2).arg(markedBeforeErase.bottom(), 0, 'f', 2);
        return false;
    }
    action("actionUndo")->trigger();
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 1; }))
        return fail("Selection-first eraser did not preserve native undo");
    action("actionUndo")->trigger();
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 0; }))
        return fail("Initial colored marker did not preserve native undo");
    if (previousColor.isValid()) QSettings().setValue(settingKey, previousColor);
    else QSettings().remove(settingKey);

    checkpoint("Reader phase: transparent on-page FreeText note");
    bool freeTextEditor = false;
    QTimer fillFreeText;
    QObject::connect(&fillFreeText, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            if (dialog->objectName() == QStringLiteral("LunaFreeTextEditor")) {
                if (auto* input = dialog->findChild<QPlainTextEdit*>(QStringLiteral("LunaFreeTextContents"))) {
                    freeTextEditor = true;
                    input->setPlainText(QStringLiteral("LUNA transparent on-page note"));
                    dialog->accept();
                }
            }
        }
    });
    fillFreeText.start(30);
    click(lunaTextBox);
    if (!lunaTextBox->isChecked()) return fail("LUNA on-page note mode did not activate");
    mouse(widget,QEvent::MouseButtonPress,notePoint,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,notePoint,Qt::LeftButton,Qt::NoButton);
    fillFreeText.stop();
    if (!freeTextEditor || !waitFor([&] { return annotations(pdf::AnnotationType::FreeText) == 1; }) ||
        lunaTextBox->isChecked() || !select->isChecked())
        return fail("LUNA transparent FreeText note missing or did not restore selection");
    // A single click near the edge of a 300x220 PDF used to create the
    // default 180x68 box partially beyond the sheet. Check actual PDF geometry,
    // not just an in-memory annotation count.
    const QRectF pageCrop = controller->getDocument()->getCatalog()->getPage(0)->getCropBox().normalized();
    bool defaultBoxWithinPage = false;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() == pdf::AnnotationType::FreeText) {
            const QRectF box = item.annotation->getRectangle().normalized();
            defaultBoxWithinPage = box.width() >= 8 && box.height() >= 8 && pageCrop.contains(box);
        }
    }
    if (!defaultBoxWithinPage) return fail("LUNA default FreeText escaped PDF crop bounds");
    action("actionUndo")->trigger();
    if (!waitFor([&] { return annotations(pdf::AnnotationType::FreeText) == 0; }))
        return fail("LUNA FreeText note did not participate in native undo");
    auto chooseColor = [&](QColor color) {
        pdf::PDFAnnotationStyleWidget* style = nullptr;
        for (auto* candidate : window.findChildren<pdf::PDFAnnotationStyleWidget*>())
            if (candidate->isVisible()) style = candidate;
        if (!style) return false;
        auto* button = style->findChild<QPushButton*>();
        if (!button) return false;
        bool chosen = false;
        QTimer choose;
        QObject::connect(&choose, &QTimer::timeout, &window, [&] {
            if (auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget())) {
                chosen = true; dialog->setCurrentColor(color); dialog->accept();
            }
        });
        choose.start(50); button->click(); choose.stop();
        return chosen && style->getStyle().strokeColor == color;
    };
    // The native highlighter selects text by dragging in its own tool mode.
    // Zoom out temporarily so the synthetic line fits the hosted desktop.
    proxy->zoom(1.0);
    checkpoint("Editor phase: native highlight drag");
    click(highlight);
    if (!highlight->isChecked() || !controller->getToolManager()->getActiveTool())
        return fail("Native highlighter action did not activate its tool");
    if (!chooseColor(Qt::green)) return fail("Native highlighter color chooser failed");
    if (!waitFor([&] { return points(start,end,notePoint); })) return fail("Synthetic annotation points outside viewport");
    mouse(widget, QEvent::MouseMove, start, Qt::NoButton, Qt::NoButton);
    mouse(widget, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 1; }))
        return fail("Native highlight drag did not create one annotation");
    std::vector<pdf::PDFReal> highlightColor;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
        if (item.annotation->getType() == pdf::AnnotationType::Highlight) highlightColor = item.annotation->getColor();
    if (highlightColor.empty()) return fail("Highlight has no persisted color");
    if (!waitFor([&] { return select->isChecked(); })) return fail("Highlighter did not return to text selection");

    checkpoint("Editor phase: native sticky note input");
    click(note);
    QString noteText = QStringLiteral("LUNA synthetic note round trip");
    bool enteredNote = false;
    QTimer input;
    QObject::connect(&input, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            enteredNote = true;
            dialog->setTextValue(noteText);
            dialog->accept();
        }
    });
    input.start(50);
    // The native pick tool updates its snap point during mouse movement.
    mouse(widget, QEvent::MouseMove, notePoint, Qt::NoButton, Qt::NoButton);
    mouse(widget, QEvent::MouseButtonPress, notePoint, Qt::LeftButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseButtonRelease, notePoint, Qt::LeftButton, Qt::NoButton);
    input.stop();
    if (!enteredNote || !waitFor([&] { return annotations(pdf::AnnotationType::Text) == 1; }))
        return fail("Native sticky note input did not create one annotation");
    if (!waitFor([&] { return select->isChecked(); })) return fail("Sticky note did not return to text selection");
    auto annotationPoint = [&](pdf::AnnotationType type) {
        const auto snapshot = proxy->getSnapshot();
        const auto* page = snapshot.getPageSnapshot(0);
        if (page) for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
            if (item.annotation->getType() != type) continue;
            QRectF rectangle = item.annotation->getRectangle();
            const auto matrix = pdfWidget->getAnnotationManager()->prepareTransformations(page->pageToDeviceMatrix,
                pdfWidget, item.annotation->getEffectiveFlags(), controller->getDocument()->getCatalog()->getPage(0), rectangle);
            return matrix.mapRect(rectangle).center().toPoint();
        }
        return QPoint(-1,-1);
    };
    checkpoint("Reader phase: single-click native note popup and edit");
    bool sawNote = false, editedNote = false;
    const QString revised = QStringLiteral("LUNA synthetic edited note");
    QTimer editNote;
    QObject::connect(&editNote, &QTimer::timeout, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) dialog = qobject_cast<QDialog*>(QApplication::activePopupWidget());
        if (!dialog) return;
        if (auto* edit = dialog->findChild<QPushButton*>(QStringLiteral("LunaEditNote"))) {
            sawNote = true; edit->click(); return;
        }
        if (dialog->inherits("pdf::PDFEditObjectDialog")) {
            for (auto* text : dialog->findChildren<QTextBrowser*>()) if (text->toPlainText() == noteText && !text->isReadOnly() && text->isEnabled()) {
                text->setPlainText(revised); editedNote = true; dialog->accept(); return;
            }
        }
    });
    editNote.start(50);
    const QPoint noteClick = annotationPoint(pdf::AnnotationType::Text);
    mouse(widget,QEvent::MouseButtonPress,noteClick,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,noteClick,Qt::LeftButton,Qt::NoButton);
    editNote.stop();
    if (!sawNote || !editedNote) return fail("Single-click native note view/edit failed");
    noteText = revised;
    bool cancelledExit = false;
    QTimer cancelExit;
    QObject::connect(&cancelExit, &QTimer::timeout, &window, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            if (auto* cancel = box->button(QMessageBox::Cancel)) { cancelledExit = true; cancel->click(); }
    });
    checkpoint("Reader phase: unsaved window close confirmation");
    cancelExit.start(50); const bool closed = window.close(); cancelExit.stop();
    if (!cancelledExit || closed || !window.isVisible()) return fail("Unsaved close confirmation not preserved");

    checkpoint("Editor phase: native Save As dialog");
    if (!waitFor([&] { return saveAs->isEnabled() && window.isEnabled(); }))
        return fail("Native Save As action remained unavailable");
    if (!verifyCancelledLibraryMove(window, error)) return false;
    bool choseCopy = false;
    QString selectionError;
    QTimer chooseFile;
    QObject::connect(&chooseFile, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            choseCopy = selectSyntheticCopy(*dialog, saved, selectionError);
            if (!choseCopy) { dialog->reject(); return; }
            QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
        }
    });
    chooseFile.start(50);
    saveAs->trigger();
    chooseFile.stop();
    if (!choseCopy) { error = selectionError.isEmpty() ? QStringLiteral("Native Save As did not open its dialog") : selectionError; return false; }
    if (!QFileInfo::exists(saved)) return fail("Native Save As returned without the expected PDF copy");
    if (readFile(saved).isEmpty()) return fail("Native Save As wrote an empty PDF copy");
    if (!sameExistingFile(controller->getOriginalFileName(), saved))
        return fail("Native Save As did not switch the current document to the copy");
    if (readFile(original) != originalBytes) return fail("Save As modified synthetic original");
    if (!select->isChecked()) select->trigger();
    if (!controller->askForSaveDocumentBeforeClose()) return fail("Saved document remains dirty");
    checkpoint("Editor phase: reopen annotated copy from disk");
    controller->closeDocument();
    controller->openDocument(saved);
    if (!waitFor([&] {
        const auto* document = controller->getDocument();
        return document && document->getCatalog()->getPageCount() == 2 && controller->canClose();
    })) return fail("Annotated copy did not reopen");
    if (annotations(pdf::AnnotationType::Highlight) != 1 || annotations(pdf::AnnotationType::Text) != 1)
        return fail("Highlight or note lost after disk save and reopen");
    bool noteSurvived = false;
    bool colorSurvived = false;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() == pdf::AnnotationType::Text)
            noteSurvived = item.annotation->getContents() == noteText;
        if (item.annotation->getType() == pdf::AnnotationType::Highlight)
            colorSurvived = item.annotation->getColor() == highlightColor;
    }
    if (!noteSurvived || !colorSurvived || readFile(original) != originalBytes)
        return fail("Annotation contents, color or original-preservation check failed");

    checkpoint("Reader phase: annotation-only deletion and Ctrl+S persistence");
    proxy->zoom(1.0); proxy->goToPage(0);
    if (!waitFor([&] { return select->isChecked(); })) return fail("Default selection missing after reopen");
    click(action("actionDeleteAnnotation"));
    const QPoint cancelPoint = annotationPoint(pdf::AnnotationType::Text);
    mouse(widget,QEvent::MouseButtonPress,cancelPoint,Qt::LeftButton,Qt::LeftButton);
    key(widget,Qt::Key_Escape,Qt::NoModifier);
    mouse(widget,QEvent::MouseButtonRelease,cancelPoint,Qt::LeftButton,Qt::NoButton);
    if (annotations(pdf::AnnotationType::Text) != 1 || !select->isChecked()) return fail("Escape did not cancel annotation deletion before mouse release");
    auto erase = [&](pdf::AnnotationType type) {
        click(action("actionDeleteAnnotation"));
        const QPoint point = annotationPoint(type);
        mouse(widget,QEvent::MouseButtonPress,point,Qt::LeftButton,Qt::LeftButton);
        mouse(widget,QEvent::MouseButtonRelease,point,Qt::LeftButton,Qt::NoButton);
    };
    erase(pdf::AnnotationType::Text);
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Text) == 0 && select->isChecked(); })) return fail("Native note deletion failed");
    action("actionUndo")->trigger();
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Text) == 1; })) return fail("Native note-delete undo failed");
    erase(pdf::AnnotationType::Highlight);
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 0 && select->isChecked(); })) return fail("Native highlight deletion failed");
    selectAll->trigger();
    if (!controller->getToolManager()->getSelectTextTool()->getSelectedText().contains(QStringLiteral("LUNA synthetic smoke test")))
        return fail("Annotation eraser damaged PDF text");
    int saves = 0;
    if (!waitFor([&] { return action("actionSave")->isEnabled() && window.isEnabled(); })) return fail("Native save remained busy after erasing");
#ifdef Q_OS_WIN
    checkpoint("Reader phase: locked-file save failure preserves disk and unsaved edits");
    const QByteArray beforeFailedSave = readFile(saved);
    auto* undoState = controller->findChild<pdfviewer::PDFUndoRedoManager*>();
    if (!undoState || undoState->isCurrentSaved()) return fail("Save-failure fixture has no unsaved edits");
    const HANDLE locked = CreateFileW(reinterpret_cast<LPCWSTR>(saved.utf16()), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (locked == INVALID_HANDLE_VALUE) return fail("Cannot lock synthetic save-failure target");
    bool sawSaveError = false;
    QTimer dismissError;
    QObject::connect(&dismissError, &QTimer::timeout, &window, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            sawSaveError = box->icon() == QMessageBox::Critical;
            box->accept();
        }
    });
    dismissError.start(30); widget->setFocus(); key(widget,Qt::Key_S,Qt::ControlModifier); dismissError.stop();
    CloseHandle(locked);
    if (!sawSaveError || readFile(saved) != beforeFailedSave || undoState->isCurrentSaved() ||
        annotations(pdf::AnnotationType::Highlight) != 0 || annotations(pdf::AnnotationType::Text) != 1)
        return fail("Native failed save lost original bytes or unsaved annotation state");
#endif
    const auto saveConnection = QObject::connect(action("actionSave"), &QAction::triggered, &window, [&] { ++saves; });
    widget->setFocus(); key(widget, Qt::Key_S, Qt::ControlModifier);
    QObject::disconnect(saveConnection);
    if (saves != 1) return fail("Ctrl+S shortcut did not invoke native save");
    // PDF4QT saves synchronously. Check the actual save outcome, not just that
    // the shortcut emitted QAction::triggered. A failed write must never
    // appear to be a successful annotation round trip.
    const auto* savedState = controller->findChild<pdfviewer::PDFUndoRedoManager*>();
    if (!savedState || !savedState->isCurrentSaved() ||
        !sameExistingFile(controller->getOriginalFileName(), saved) ||
        readFile(saved).isEmpty())
        return fail("Ctrl+S did not persist the current annotated PDF copy");
#ifdef Q_OS_WIN
    if (readFile(saved) == beforeFailedSave)
        return fail("Ctrl+S left the original annotated PDF bytes unchanged");
#endif
    checkpoint("Reader phase: reopened file annotation state independent of selected tool");
    controller->closeDocument(); controller->openDocument(saved);
    // The active text-selection QAction is a UI state, not a proof that the
    // asynchronous PDF open has finished. Await actual file/page load FIRST,
    // and independently inspect the annotations from the reloaded document.
    if (!waitFor([&] {
        const auto* doc = controller->getDocument();
        return doc && doc->getCatalog() && doc->getCatalog()->getPageCount() == 2 &&
            controller->canClose() && !controller->getIsBusy() &&
            window.isEnabled() &&
            sameExistingFile(controller->getOriginalFileName(), saved);
    }))
        return fail("Annotated copy failed to fully reopen after Ctrl+S");
    if (annotations(pdf::AnnotationType::Highlight) != 0 ||
        annotations(pdf::AnnotationType::Text) != 1) {
        error = QStringLiteral("Deleted annotation returned after save and reopen: highlights=%1 notes=%2 saved=%3 path=%4")
            .arg(annotations(pdf::AnnotationType::Highlight))
            .arg(annotations(pdf::AnnotationType::Text))
            .arg(savedState->isCurrentSaved())
            .arg(controller->getOriginalFileName());
        return false;
    }
    if (!select->isChecked()) select->trigger();
    if (!waitFor([&] { return select->isChecked(); }))
        return fail("Text selection mode unavailable after reopening saved annotations");
    // Restore a native highlight for the final reading-layout captures.
    // A document and the checked selection action can precede completion of
    // asynchronous text indexing. The native controller disables the window
    // while busy; clicking its disabled tool button is correctly ignored.
    if (!waitFor([&] { return window.isEnabled() && highlight->isEnabled(); }))
        return fail("Native reader remained busy after final reopen");
    proxy->zoom(1.0); proxy->goToPage(0); click(highlight);
    if (!highlight->isChecked() || !controller->getToolManager()->getActiveTool())
        return fail("Native highlighter did not activate after final reopen");
    if (!chooseColor(Qt::yellow)) return fail("Native highlight color reset failed");
    if (!waitFor([&] { return points(start,end,notePoint); })) return fail("Final glyph points outside viewport");
    mouse(widget,QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,end,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,end,Qt::LeftButton,Qt::NoButton);
    if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 1 && select->isChecked(); })) return fail("Native highlight recreation failed");
    // Persist the new on-page text box through the actual PDF writer, not just
    // Undo. Test its original text and its independent annotation type after a
    // fresh document open. The existing icon-style sticky note must also remain.
    checkpoint("Reader phase: FreeText save and reopen");
    const QString persistedFreeText = QStringLiteral("LUNA persistent transparent text box");
    bool enteredPersistedFreeText = false;
    QTimer persistedTextInput;
    QObject::connect(&persistedTextInput, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            if (dialog->objectName() == QStringLiteral("LunaFreeTextEditor")) {
                if (auto* input = dialog->findChild<QPlainTextEdit*>(QStringLiteral("LunaFreeTextContents"))) {
                    enteredPersistedFreeText = true;
                    input->setPlainText(persistedFreeText);
                    dialog->accept();
                }
            }
        }
    });
    persistedTextInput.start(30);
    if (!waitFor([&] { return lunaTextBox->isEnabled(); }))
        return fail("LUNA FreeText tool unavailable after final highlight");
    click(lunaTextBox);
    if (!lunaTextBox->isChecked()) return fail("LUNA persistent FreeText entry did not start");
    if (!waitFor([&] { return points(start,end,notePoint); }))
        return fail("LUNA persistent FreeText coordinates outside viewport");
    // Test an explicitly dragged, fully visible FreeText box. The earlier
    // single-click/Undo case already covers the default 180x68 PDF-point size;
    // a click near the edge can place that box's *center* outside the viewport,
    // making a subsequent double-click impossible without scrolling.
    const auto visibleSnapshot = proxy->getSnapshot();
    const auto* visiblePage = visibleSnapshot.getPageSnapshot(0);
    if (!visiblePage) return fail("FreeText drag has no visible page snapshot");
    const QRectF visiblePageRect = visiblePage->rect.intersected(QRectF(widget->rect()));
    if (visiblePageRect.width() < 90 || visiblePageRect.height() < 64)
        return fail("FreeText drag has insufficient visible page area");
    const QPoint boxCenter = visiblePageRect.center().toPoint();
    const QPoint boxStart = boxCenter - QPoint(34, 20);
    const QPoint boxEnd = boxCenter + QPoint(34, 20);
    QPointF localBoxStart, localBoxEnd;
    if (!widget->rect().contains(boxStart) || !widget->rect().contains(boxEnd) ||
        proxy->getPageUnderPoint(boxStart, &localBoxStart) != 0 ||
        proxy->getPageUnderPoint(boxEnd, &localBoxEnd) != 0 ||
        QRectF(localBoxStart, localBoxEnd).normalized().width() < 8 ||
        QRectF(localBoxStart, localBoxEnd).normalized().height() < 8)
        return fail("FreeText drag rectangle is not fully inside the visible PDF page");
    mouse(widget,QEvent::MouseButtonPress,boxStart,Qt::LeftButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseMove,boxEnd,Qt::NoButton,Qt::LeftButton);
    mouse(widget,QEvent::MouseButtonRelease,boxEnd,Qt::LeftButton,Qt::NoButton);
    persistedTextInput.stop();
    if (!enteredPersistedFreeText || !waitFor([&] { return annotations(pdf::AnnotationType::FreeText) == 1; }))
        return fail("LUNA persistent FreeText was not added to the document");

    checkpoint("Reader phase: PowerPoint-style FreeText select and drag");
    auto freeTextBox = [&] {
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
            if (item.annotation->getType() == pdf::AnnotationType::FreeText)
                return item.annotation->getRectangle().normalized();
        return QRectF();
    };
    const QRectF beforeMove = freeTextBox();
    const QPoint moveFrom = annotationPoint(pdf::AnnotationType::FreeText);
    const QPoint moveTo = moveFrom + QPoint(18, 12);
    if (!beforeMove.isValid() || !widget->rect().contains(moveFrom) ||
        !widget->rect().contains(moveTo))
        return fail("FreeText move test point outside PDF viewport");
    mouse(widget,QEvent::MouseButtonPress,moveFrom,Qt::LeftButton,Qt::LeftButton);
    checkpoint("Reader phase: FreeText move pressed");
    mouse(widget,QEvent::MouseMove,moveTo,Qt::NoButton,Qt::LeftButton);
    checkpoint("Reader phase: FreeText move previewed");
    mouse(widget,QEvent::MouseButtonRelease,moveTo,Qt::LeftButton,Qt::NoButton);
    checkpoint("Reader phase: FreeText move released");
    if (!waitFor([&] {
        const QRectF moved = freeTextBox();
        return moved.isValid() &&
            (moved.topLeft() - beforeMove.topLeft()).manhattanLength() > 2 &&
            qAbs(moved.width() - beforeMove.width()) < 0.5 &&
            qAbs(moved.height() - beforeMove.height()) < 0.5;
    })) return fail("FreeText could not be dragged using text-selection mode");

    checkpoint("Reader phase: PowerPoint-style FreeText resize handles");
    const QRectF beforeResize = freeTextBox();
    const auto gripSnapshot = proxy->getSnapshot();
    const auto* gripPage = gripSnapshot.getPageSnapshot(0);
    if (!gripPage) return fail("FreeText resize page is not visible");
    const QPoint grip = gripPage->pageToDeviceMatrix.mapRect(beforeResize).normalized().bottomRight().toPoint();
    const QPoint gripEnd = grip + QPoint(12, 9);
    if (!widget->rect().contains(grip) || !widget->rect().contains(gripEnd))
        return fail("FreeText native resize handle offscreen");
    mouse(widget,QEvent::MouseButtonPress,grip,Qt::LeftButton,Qt::LeftButton);
    checkpoint("Reader phase: FreeText resize pressed");
    mouse(widget,QEvent::MouseMove,gripEnd,Qt::NoButton,Qt::LeftButton);
    checkpoint("Reader phase: FreeText resize previewed");
    mouse(widget,QEvent::MouseButtonRelease,gripEnd,Qt::LeftButton,Qt::NoButton);
    checkpoint("Reader phase: FreeText resize released");
    if (!waitFor([&] {
        const QRectF resized = freeTextBox();
        return resized.isValid() &&
            (qAbs(resized.width() - beforeResize.width()) > 1 ||
             qAbs(resized.height() - beforeResize.height()) > 1);
    })) return fail("FreeText corner handle did not resize the native PDF text box");

    // Editing an existing on-page FreeText must not require raw PDF-object
    // editing, nor should a double-click consume the native resize handles.
    checkpoint("Reader phase: FreeText double-click edit");
    const QString updatedFreeText = QStringLiteral("LUNA edited transparent text box");
    bool editedFreeText = false;
    QTimer reviseFreeText;
    QObject::connect(&reviseFreeText, &QTimer::timeout, &window, [&] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            if (dialog->objectName() == QStringLiteral("LunaFreeTextEditDialog")) {
                if (auto* input = dialog->findChild<QPlainTextEdit*>(QStringLiteral("LunaFreeTextEditContents"))) {
                    if (input->toPlainText() == persistedFreeText) {
                        editedFreeText = true;
                        input->setPlainText(updatedFreeText);
                        dialog->accept();
                    }
                }
            }
        }
    });
    const QPoint editPosition = annotationPoint(pdf::AnnotationType::FreeText);
    if (!widget->rect().contains(editPosition)) {
        error = QStringLiteral("LUNA FreeText edit target offscreen: actual=(%1,%2), expected drag center=(%3,%4), viewport=%5x%6")
            .arg(editPosition.x()).arg(editPosition.y()).arg(boxCenter.x()).arg(boxCenter.y())
            .arg(widget->width()).arg(widget->height());
        return false;
    }
    reviseFreeText.start(30);
    mouse(widget, QEvent::MouseButtonDblClick, editPosition, Qt::LeftButton, Qt::LeftButton);
    reviseFreeText.stop();
    if (!editedFreeText || !waitFor([&] {
        for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations)
            if (item.annotation->getType() == pdf::AnnotationType::FreeText)
                return item.annotation->getContents() == updatedFreeText;
        return false;
    })) return fail("LUNA FreeText double-click edit did not update the annotation");

    if (!waitFor([&] { return action("actionSave")->isEnabled() && window.isEnabled(); }))
        return fail("Native final save remained busy");
    const QByteArray preFreeTextSave = readFile(saved);
    int finalSaveTriggers = 0;
    const auto finalSaveSignal = QObject::connect(action("actionSave"), &QAction::triggered,
        &window, [&] { ++finalSaveTriggers; });
    widget->setFocus(); key(widget,Qt::Key_S,Qt::ControlModifier);
    QObject::disconnect(finalSaveSignal);
    if (finalSaveTriggers != 1)
        return fail("Ctrl+S did not invoke native FreeText save");
    // Saving is synchronous in pinned PDF4QT; prove the updated file actually
    // landed on disk before closing and asynchronously reopening it.
    if (!savedState || !savedState->isCurrentSaved() ||
        !sameExistingFile(controller->getOriginalFileName(), saved) ||
        readFile(saved).isEmpty() || readFile(saved) == preFreeTextSave)
        return fail("Native FreeText changes were not persisted by Ctrl+S");
    if (readFile(original) != originalBytes) return fail("Reader regressions modified original PDF");
    checkpoint("Reader phase: FreeText persisted disk bytes, wait for actual reopen");
    controller->closeDocument();
    controller->openDocument(saved);
    // Unlike synchronous Ctrl+S, PDF4QT openDocument() schedules a future
    // loader. The text-selection QAction is independent of the file's load
    // status and can legitimately be unchecked during the completed reopen.
    if (!waitFor([&] {
        const auto* doc = controller->getDocument();
        return doc && doc->getCatalog() && doc->getCatalog()->getPageCount() == 2 &&
            controller->canClose() && !controller->getIsBusy() && window.isEnabled() &&
            sameExistingFile(controller->getOriginalFileName(), saved);
    })) {
        error = QStringLiteral("LUNA FreeText persisted document did not reopen: document=%1 busy=%2 enabled=%3 file=%4")
            .arg(bool(controller->getDocument())).arg(controller->getIsBusy())
            .arg(window.isEnabled()).arg(controller->getOriginalFileName());
        return false;
    }
    // Check actual persisted annotations before activating any reading tool.
    if (annotations(pdf::AnnotationType::Highlight) != 1 ||
        annotations(pdf::AnnotationType::Text) != 1 ||
        annotations(pdf::AnnotationType::FreeText) != 1)
        return fail("LUNA FreeText save/reopen changed native annotation counts");
    bool persistedContentsFound = false;
    for (const auto& item : pdfWidget->getAnnotationManager()->getPageAnnotations(0).annotations) {
        if (item.annotation->getType() == pdf::AnnotationType::FreeText)
            persistedContentsFound = item.annotation->getContents() == updatedFreeText;
    }
    if (!persistedContentsFound || readFile(original) != originalBytes)
        return fail("LUNA FreeText text or original PDF bytes changed on disk");
    // Tool readiness is a separate UI invariant, not evidence of saved PDF
    // data. Explicitly activate it after all annotation checks have passed.
    if (!select->isChecked()) select->trigger();
    if (!waitFor([&] { return select->isChecked(); }))
        return fail("Native text-selection tool unavailable after FreeText reopen");
    checkpoint("Reader phase: native print dialog open and cancel");
    if (!QPrinterInfo::availablePrinters().isEmpty()) {
        auto* printAction = action("actionPrint");
        if (!printAction)
            return fail("Native print QAction missing after PDF reopen");
        // PDF4QT independently tracks its asynchronous document future. A
        // reopened PDF can satisfy canClose() and getIsBusy()==false before
        // updateActionsAvailability() enables printing on the next GUI turn.
        // Do not synthesize Ctrl+P while the real QAction is still disabled.
        if (!waitFor([&] { return printAction->isEnabled(); })) {
            error = QStringLiteral("Native print QAction stayed disabled after PDF reopen: busy=%1 canClose=%2 document=%3")
                .arg(controller->getIsBusy()).arg(controller->canClose())
                .arg(bool(controller->getDocument()));
            return false;
        }
        std::atomic_int nativePrintTriggers{0};
        const bool printActionEnabledBefore = printAction->isEnabled();
        const int printerCandidates = QPrinterInfo::availablePrinters().size();
        const auto printSignal = QObject::connect(printAction, &QAction::triggered,
            &window, [&] { ++nativePrintTriggers; });
#ifdef Q_OS_WIN
        // QPrintDialog::exec uses PrintDlgEx directly on Windows, bypassing
        // QDialog::exec and QApplication::activeModalWidget(). Its native
        // modal loop also need not dispatch a Qt timer. Cancel from Win32.
        // The embedded PDF4QT editor is a child HWND. Windows PrintDlgEx
        // uses the real top-level LUNA shell as the modal owner; testing
        // against the embedded child HWND rejected a valid native dialog.
        const HWND editorWindow = reinterpret_cast<HWND>(window.winId());
        const HWND printOwner = GetAncestor(editorWindow, GA_ROOT);
        if (!printOwner)
            return fail("Native top-level print dialog owner was unavailable");
        PrintCancellation cancellation{GetCurrentProcessId(),
                                      GetWindowThreadProcessId(printOwner, nullptr),
                                      printOwner};
        std::atomic_bool finished{false};
        std::thread cancelPrint([&] {
            // Keep cancelling while the native modal loop is active; a
            // single posted IDCANCEL may be consumed before initialization.
            for (int i = 0; i < 300 && !finished; ++i) {
                EnumWindows(cancelNativePrintWindow, reinterpret_cast<LPARAM>(&cancellation));
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            // Persist a small native diagnostic for a timed-out smoke run.
            // The synthetic CI artifact contains no private PDF content.
            QFile diagnostic(reportPath + QStringLiteral(".print-probe.txt"));
            if (diagnostic.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                diagnostic.write(QStringLiteral("ownedDialogs=%1 cancelRequests=%2 seen=%3 finished=%4\n")
                    .arg(cancellation.ownedDialogs.load())
                    .arg(cancellation.cancelRequests.load())
                    .arg(cancellation.seen.load()).arg(finished.load()).toUtf8());
                diagnostic.write(QStringLiteral("actionTriggers=%1 actionEnabledBefore=%2 printersAvailable=%3\n")
                    .arg(nativePrintTriggers.load()).arg(printActionEnabledBefore)
                    .arg(printerCandidates).toUtf8());
            }
        });
        key(widget,Qt::Key_P,Qt::ControlModifier);
        // The native print dialog can be created on a queued GUI turn AFTER
        // the synthesized shortcut returns. Keep the Win32 cancellation
        // observer alive while Qt processes that turn. Never accept a run
        // solely because the QAction fired; a cancelable native dialog must
        // actually have been observed.
        if (!cancellation.seen.load())
            waitFor([&] { return cancellation.seen.load(); });
        finished = true; cancelPrint.join();
        const bool sawPrint = cancellation.seen.load();
#else
        bool sawPrint = false;
        QTimer cancelPrint;
        QObject::connect(&cancelPrint,&QTimer::timeout,&window,[&] {
            if (auto* dialog = qobject_cast<QPrintDialog*>(QApplication::activeModalWidget())) {
                sawPrint = true; dialog->reject();
            }
        });
        cancelPrint.start(50); key(widget,Qt::Key_P,Qt::ControlModifier); cancelPrint.stop();
#endif
        QObject::disconnect(printSignal);
        if (nativePrintTriggers.load() != 1)
            return fail("Ctrl+P did not dispatch the native print QAction exactly once");
        if (!sawPrint) return fail("Ctrl+P dispatched but did not open a cancellable native print dialog");
        qInfo("[PASS] Native Ctrl+P dispatched once; print dialog opened and cancelled without a print job.");
    } else {
        qInfo("[NOTICE] No system printer on runner: physical print dialog not exercised; native action retained.");
    }

    proxy->setPageLayout(pdf::PageLayout::OneColumn);
    proxy->zoom(2.0);
#ifdef Q_OS_WIN
    // Verify the live native window exposes both shell icon sizes. Also compare
    // Qt's applied icon pixels with the official resource, not just a filename.
    const HWND nativeWindow = reinterpret_cast<HWND>(window.winId());
    auto iconHandle = [&](WPARAM kind, int fallback) {
        auto handle = SendMessageW(nativeWindow, WM_GETICON, kind, 0);
        return handle ? handle : GetClassLongPtrW(nativeWindow, fallback);
    };
    if (!iconHandle(ICON_BIG, GCLP_HICON) || !iconHandle(ICON_SMALL, GCLP_HICONSM))
        return fail("Native window/titlebar shell icon handles missing");
    const QIcon official(QStringLiteral(":/luna/LUNA-Moon.ico"));
    if (official.isNull() || window.windowIcon().pixmap(32,32).toImage() != official.pixmap(32,32).toImage())
        return fail("Live window icon differs from official moon resource");
    // Actual isolated hosted Windows desktop, before the later off-screen Qt
    // layout captures. This includes shell/taskbar context for visual review.
    window.activateWindow();
    QCoreApplication::processEvents();
    if (!window.screen() || !window.screen()->grabWindow(0).save(reportPath + QStringLiteral(".desktop.png")))
        return fail("Could not capture actual Windows desktop for shell icon review");
#endif
    return true;
}
}
