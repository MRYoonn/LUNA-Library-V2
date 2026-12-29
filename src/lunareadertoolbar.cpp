// SPDX-License-Identifier: MIT
// Presentation and input adapters only; PDF4QT owns all document operations.
#include "lunareadertoolbar.h"
#include "lunalibrary.h"
#include "pdfeditormainwindow.h"
#include "pdfprogramcontroller.h"
#include "pdfdrawwidget.h"
#include "pdfdrawspacecontroller.h"
#include "pdfcompiler.h"
#include "pdfwidgetannotation.h"
#include "pdfwidgettool.h"
#include "pdftextlayout.h"
#include "pdfdocumentbuilder.h"
#include "pdfdocument.h"
#include "pdfaction.h"

#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QSvgRenderer>
#include <QComboBox>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QApplication>
#include <QDialog>
#include <QTabWidget>
#include <QGroupBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPlainTextEdit>
#include <QFontComboBox>
#include <QColorDialog>
#include <QCheckBox>
#include <QRubberBand>
#include <QMessageBox>
#include <QDoubleSpinBox>
#include <QFontMetrics>
#include <QFont>
#include <QIconEngine>
#include <QKeyEvent>
#include <QKeySequence>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>
#include <QTreeWidget>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QScrollBar>
#include <QCursor>
#include <QtMath>
#include <QPointer>
#include <QPushButton>
#include <QHBoxLayout>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <algorithm>
#include <memory>
#include <utility>

namespace luna {
namespace {
QString chromeExecutable() {
#ifdef Q_OS_WIN
    const QString appPaths = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe");
    for (const QString& hive : {QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKEY_LOCAL_MACHINE")}) {
        const QSettings registration(hive + QLatin1Char('\\') + appPaths, QSettings::NativeFormat);
        const QFileInfo candidate(registration.value(QStringLiteral("Default")).toString());
        if (candidate.isAbsolute() && candidate.isFile() &&
            candidate.fileName().compare(QStringLiteral("chrome.exe"), Qt::CaseInsensitive) == 0)
            return candidate.absoluteFilePath();
    }
    for (const char* rootName : {"LOCALAPPDATA", "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"}) {
        const QString root = qEnvironmentVariable(rootName);
        if (root.isEmpty() || !QDir::isAbsolutePath(root)) continue;
        const QFileInfo candidate(QDir(root).filePath(QStringLiteral("Google/Chrome/Application/chrome.exe")));
        if (candidate.isFile()) return candidate.absoluteFilePath();
    }
    return QStandardPaths::findExecutable(QStringLiteral("chrome.exe"));
#elif defined(Q_OS_MAC)
    const QString app = QStringLiteral("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome");
    return QFileInfo(app).isExecutable() ? app : QString();
#else
    const QString chrome = QStandardPaths::findExecutable(QStringLiteral("google-chrome"));
    return chrome.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("google-chrome-stable")) : chrome;
#endif
}

QUrl selectionSearchUrl(const QString& selected) {
    const QByteArray query = QUrl::toPercentEncoding(selected.simplified());
    // Do not silently transmit only part of a long selection, or exceed
    // the browser/search endpoint's practical URL limit.
    if (query.isEmpty() || query.size() > 7000) return {};
    return QUrl::fromEncoded(QByteArray("https://www.google.com/search?q=") + query);
}

// One scalable stroke style, including disabled/checked states and high DPI.
class ReaderIcon final : public QIconEngine {
public:
    explicit ReaderIcon(QString name) {
        star_ = name == QStringLiteral("star");
        paperHeader_ = name == QStringLiteral("list-mode") || name == QStringLiteral("card-mode") ||
                       name.startsWith(QStringLiteral("paper-"));
        const bool inlineMemo = name == QStringLiteral("memo-inline");
        if (inlineMemo) name = QStringLiteral("note");
        if (name == QStringLiteral("panel")) name = QStringLiteral("panel-close");
        // Tab X must stay legible when the empty "PDF 열기" tab cannot close.
        // Alias the existing SVG instead of changing other toolbar close icons.
        tabClose_ = name == QStringLiteral("tab-close");
        if (tabClose_) name = QStringLiteral("close");
        ink_ = name == QStringLiteral("library") ? QByteArray("#2671C6") :
            (QStringList{QStringLiteral("folder"), QStringLiteral("documents"), QStringLiteral("recent"), QStringLiteral("star")}.contains(name) ? QByteArray("#265A9C") : QByteArray("#173869"));
        if (inlineMemo) ink_ = "#6C8CB6";
        if (tabClose_) ink_ = "#46617F";
        QFile source(QStringLiteral(":/luna/icons/ui-%1.svg").arg(name));
        if (source.open(QIODevice::ReadOnly)) svg_ = source.readAll();
    }
    QIconEngine* clone() const override { return new ReaderIcon(*this); }
    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override { return size; }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap result(size); result.fill(Qt::transparent);
        QPainter painter(&result); paint(&painter, QRect(QPoint(), size), mode, state); return result;
    }
    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        QByteArray svg = svg_;
        if (star_ && mode == QIcon::Selected) svg.replace("fill=\"none\"", "fill=\"currentColor\"");
        svg.replace("currentColor", mode == QIcon::Disabled ?
            QByteArray(tabClose_ ? "#7488A0" : star_ ? "#91A3BD" : "#9CAAC0") :
            (!paperHeader_ && (state == QIcon::On || mode == QIcon::Selected) ? QByteArray(star_ ? "#337ADA" : "#1C65BC") : ink_));
        QSvgRenderer renderer(svg); renderer.setAspectRatioMode(Qt::KeepAspectRatio);
        const QRectF bounds = rect.width() > rect.height() ? QRectF(rect.left() + 2, rect.top(), rect.height(), rect.height()) : QRectF(rect);
        renderer.render(painter, bounds);
    }
private:
    QByteArray svg_, ink_;
    bool star_ = false, tabClose_ = false, paperHeader_ = false;
};

QAction* nativeAction(pdfviewer::PDFEditorMainWindow& window, const char* name) {
    return window.findChild<QAction*>(QString::fromLatin1(name));
}

bool inMenu(pdfviewer::PDFEditorMainWindow& window, QAction* action) {
    for (auto* menu : window.findChildren<QMenu*>()) if (menu->actions().contains(action)) return true;
    return false;
}

// Visual anchor for browser-like vertical autoscroll. Unlike PDF4QT's
// four-way panning cursor, this shows only the up/down directions.
class VerticalAutoscrollMarker final : public QWidget {
public:
    explicit VerticalAutoscrollMarker(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("LunaVerticalAutoscrollMarker"));
        setFixedSize(36, 48);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#315277"), 1.2));
        p.setBrush(QColor(248, 251, 255, 235));
        p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 11, 11);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#315277"));
        QPolygon up; up << QPoint(18, 7) << QPoint(11, 17) << QPoint(25, 17);
        QPolygon down; down << QPoint(11, 31) << QPoint(25, 31) << QPoint(18, 41);
        p.drawPolygon(up);
        p.drawPolygon(down);
        p.setBrush(QColor("#FFFFFF"));
        p.setPen(QPen(QColor("#315277"), 1.2));
        p.drawEllipse(QPoint(18, 24), 4, 4);
    }
};

struct HighlightPreset { const char* label; const char* value; };
constexpr HighlightPreset kHighlightPresets[] = {
    {"노란색", "#FFE049"}, {"초록색", "#A3E6A4"},
    {"분홍색", "#FFB3CF"}, {"파란색", "#9FCAFF"},
    {"주황색", "#FFC58A"}, {"보라색", "#C7B2FF"},
    {"민트색", "#A3E8DF"}, {"회색", "#CED4DE"}
};

// Personalize which marker buttons appear, not the PDF's annotations.
// The common toolbar reads this library-wide setting whenever tabs change.
const QString kPinnedMarkerKey=QStringLiteral("annotations/pinnedHighlightSwatches");
const QString kCustomMarkerKey=QStringLiteral("annotations/customHighlightColor");
QStringList pinnedMarkerIds() {
    const QVariant stored=QSettings().value(kPinnedMarkerKey);
    const QStringList values=stored.isValid()?stored.toStringList():
        QStringList{QStringLiteral("1"),QStringLiteral("2"),QStringLiteral("3")};
    QStringList safe;
    for (const QString& id : values) {
        bool numeric=false;
        const int index=id.toInt(&numeric);
        if ((numeric && index>=1 && index<=8) || id==QStringLiteral("custom"))
            if (!safe.contains(id)) safe.append(id);
    }
    return safe;
}
void savePinnedMarkerIds(const QStringList& ids) {
    QSettings().setValue(kPinnedMarkerKey,ids);
}

class HighlightSwatchIcon final : public QIconEngine {
public:
    explicit HighlightSwatchIcon(QColor color) : color_(color) {}
    QIconEngine* clone() const override { return new HighlightSwatchIcon(*this); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap result(size); result.fill(Qt::transparent);
        QPainter painter(&result); paint(&painter, QRect(QPoint(), size), mode, state);
        return result;
    }
    void paint(QPainter* painter, const QRect& rect, QIcon::Mode, QIcon::State state) override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.center());
        painter->rotate(-32);
        painter->setPen(QPen(QColor("#57677C"), 0.9));
        painter->setBrush(QColor("#F8FAFC"));
        painter->drawRoundedRect(QRectF(-4.4, -9.0, 8.8, 13.0), 1.7, 1.7);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color_);
        painter->drawRect(QRectF(-3.3, -2.5, 6.6, 5.4));
        QPolygonF nib;
        nib << QPointF(-3.8, 4) << QPointF(3.8, 4)
            << QPointF(2.4, 8.7) << QPointF(-2.4, 8.7);
        painter->drawPolygon(nib);
        painter->restore();
        if (state == QIcon::On) {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(QPen(QColor("#174C83"), 1.5));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(QRectF(rect).adjusted(0.8, 0.8, -0.8, -0.8), 3, 3);
            painter->restore();
        }
    }
private:
    QColor color_;
};

class ReadingInteraction final : public QObject {
public:
    explicit ReadingInteraction(pdfviewer::PDFEditorMainWindow& window) : QObject(&window), window_(window) {
        auto* controller = window_.getProgramController();
        draw_ = controller->getPdfWidget()->getDrawWidget()->getWidget();
        lastDocumentSource_ = controller->getOriginalFileName();
        draw_->installEventFilter(this);
        // Selection-first: drag with native SelectText, then click one color to apply once.
        // Color clicks never leave a persistent annotation/drag mode.
        reloadHighlightColor();
        chooseColor_ = new QAction(QStringLiteral("형광펜 색상 변경…"), &window_);
        chooseColor_->setObjectName(QStringLiteral("LunaHighlightColor"));
        chooseColor_->setToolTip(QStringLiteral("선택형 형광펜의 색상을 설정합니다. 툴바 버튼은 추가하지 않습니다."));
        connect(chooseColor_, &QAction::triggered, this, [this] {
            reloadHighlightColor(); // Other native tabs may have changed the shared preference.
            const QColor next = QColorDialog::getColor(color_, draw_,
                QStringLiteral("형광펜 색상"));
            if (!next.isValid()) return;
            color_ = next;
            armHighlighter(next);
        });
        // Keep the toolbar compact while exposing reading colors
        // available without repeatedly opening the system QColorDialog.
        auto* toolsMenu = window_.findChild<QMenu*>(QStringLiteral("menuTools"));
        if (!toolsMenu && window_.menuBar()) {
            toolsMenu = window_.menuBar()->addMenu(QStringLiteral("LUNA 도구"));
            toolsMenu->setObjectName(QStringLiteral("LunaToolsMenu"));
        }
        if (toolsMenu) {
            auto* palette = toolsMenu->addMenu(QStringLiteral("형광펜 색상"));
            palette->setObjectName(QStringLiteral("LunaHighlightPalette"));
            for (const auto& preset : kHighlightPresets) {
                auto* choice = palette->addAction(QString::fromUtf8(preset.label));
                choice->setCheckable(true);
                choice->setData(QString::fromLatin1(preset.value));
                connect(choice, &QAction::triggered, this, [this, choice] {
                    armHighlighter(QColor(choice->data().toString()));
                });
            }
            connect(palette, &QMenu::aboutToShow, this, [this, palette] {
                reloadHighlightColor();
                for (auto* choice : palette->actions())
                    if (choice->isCheckable())
                        choice->setChecked(QColor(choice->data().toString()) == color_);
            });
            palette->addSeparator();
            palette->addAction(chooseColor_);
        }
        // Eight clickable marker icons, each armed independently after Print/eraser.
        for (int i = 0; i < 8; ++i) {
            const QColor presetColor(QString::fromLatin1(kHighlightPresets[i].value));
            auto* swatch = new QAction(QIcon(new HighlightSwatchIcon(presetColor)),
                QString::fromUtf8(kHighlightPresets[i].label), &window_);
            swatch->setObjectName(QStringLiteral("LunaHighlightSwatch%1").arg(i + 1));
            swatch->setCheckable(false);
            swatch->setToolTip(QStringLiteral("%1 형광펜 · 텍스트를 먼저 선택한 뒤 클릭하면 적용, 선택 모드 유지").arg(QString::fromUtf8(kHighlightPresets[i].label)));
            connect(swatch, &QAction::triggered, this, [this, presetColor] {
                armHighlighter(presetColor);
            });
            swatches_.append(swatch);
        }
        syncSwatches();
        customSwatch_ = new QAction(QIcon(new HighlightSwatchIcon(
            QColor(QSettings().value(kCustomMarkerKey,QStringLiteral("#FFE049")).toString()))),
            QStringLiteral("사용자 지정 형광펜"), &window_);
        customSwatch_->setObjectName(QStringLiteral("LunaHighlightCustomSwatch"));
        customSwatch_->setToolTip(QStringLiteral("직접 등록한 형광펜 색상 · 선택한 텍스트에 한 번 적용"));
        connect(customSwatch_, &QAction::triggered, this, [this] {
            const QColor color(QSettings().value(kCustomMarkerKey,QStringLiteral("#FFE049")).toString());
            if (color.isValid()) armHighlighter(color);
        });
        eraser_ = new QAction(readerIcon(QStringLiteral("erase")), QStringLiteral("형광펜 지우개"), &window_);
        eraser_->setObjectName(QStringLiteral("LunaEraseSelected"));
        eraser_->setToolTip(QStringLiteral("텍스트를 먼저 선택한 뒤 클릭하면 해당 영역의 형광펜만 지웁니다. 텍스트 선택 모드는 유지합니다."));
        eraser_->setCheckable(false);
        connect(eraser_, &QAction::triggered, this, [this] { armEraser(); });
        // Keep the native click-to-delete action accessible in Tools for other
        // annotation types. The compact reader eraser is selection-first.
        if (toolsMenu) {
            auto* nativeDelete = nativeAction(window_, "actionDeleteAnnotation");
            if (nativeDelete && !toolsMenu->actions().contains(nativeDelete))
                toolsMenu->addAction(nativeDelete);
        }
        // Do not register one filter per PDF tab on the *entire* application.
        // This previously intercepted shell and library startup events before
        // the Reader action set was fully initialized. The draw-widget filter
        // above is sufficient for scrolling/notes and keeps tab isolation.
        autoscrollTimer_.setInterval(16);
        connect(&autoscrollTimer_, &QTimer::timeout, this, [this] { tickVerticalAutoscroll(); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive) stopVerticalAutoscroll();
            });
        // A PDF FreeText annotation is a true on-page text box rather than a
        // sticky-note icon. PDF4QT's modifier owns its save/undo machinery.
        textBox_ = new QAction(readerIcon(QStringLiteral("note")), QStringLiteral("메모 상자"), &window_);
        textBox_->setObjectName(QStringLiteral("LunaFreeTextBox"));
        textBox_->setCheckable(true);
        textBox_->setToolTip(QStringLiteral("PDF 페이지에서 드래그해 투명 메모 상자를 만듭니다. 글꼴·크기 선택 가능. Esc: 취소."));
        rubber_ = new QRubberBand(QRubberBand::Rectangle, draw_);
        rubber_->setAttribute(Qt::WA_TransparentForMouseEvents);
        if (auto* selectAction = nativeAction(window_, "actionSelectText"))
            connect(selectAction, &QAction::triggered, this, [this] {
                if (highlightArmed_) setHighlightArmed(false);
                if (eraserArmed_) { eraserArmed_ = false; eraser_->setChecked(false); }
            });
        connect(textBox_, &QAction::toggled, this, [this](bool enabled) {
            if (enabled) {
                setHighlightArmed(false);
                eraserArmed_ = false; eraser_->setChecked(false);
            }
            if (enabled && !canAnnotate()) { textBox_->setChecked(false); return; }
            if (enabled) { clearPendingSelection(); selectText(); draw_->setCursor(Qt::CrossCursor); }
            else { rubber_->hide(); drawingBox_ = false; draw_->unsetCursor(); }
        });
        auto afterAnnotation = [this](const pdf::PDFModifiedDocument&) {
            if (annotationMode()) QTimer::singleShot(0, this, [this] { selectText(); });
        };
        connect(controller->getToolManager(), &pdf::PDFToolManager::documentModified, this, afterAnnotation);
        connect(controller->getPdfWidget()->getAnnotationManager(), &pdf::PDFWidgetAnnotationManager::documentModified, this, afterAnnotation);
        connect(&window_, &QWidget::windowTitleChanged, this, [this] {
            // A dirty-marker title change is NOT a document transition.
            // Preserve the armed pen/eraser across multiple annotation drags.
            auto* controller = window_.getProgramController();
            const QString source = controller ? controller->getOriginalFileName() : QString();
            if (source == lastDocumentSource_) return;
            lastDocumentSource_ = source;
            target_ = {}; // Real document transition cancels an unfinished click.
            stopVerticalAutoscroll();
            cancelTextBoxDrag();
            clearPendingSelection();
            setHighlightArmed(false);
            eraserArmed_ = false; eraser_->setChecked(false);
            textBox_->setChecked(false);
            QTimer::singleShot(0, this, [this] {
                auto* c = window_.getProgramController();
                if (c->getDocument() && !c->getToolManager()->getActiveTool()) selectText();
            });
        });
    }
private:
    // The color is a library-wide setting, not an isolated per-tab preference.
    // Refresh on menu open and on application so inactive editor tabs cannot
    // keep painting with a stale color after another tab changes it.
    void reloadHighlightColor() {
        const QColor saved(QSettings().value(QStringLiteral("annotations/highlightColor"),
            QStringLiteral("#FFE049")).toString());
        if (saved.isValid()) color_ = saved;
        syncSwatches();
    }
    void syncSwatches() {
        // The swatches are one-shot actions, never persistent mode toggles.
        for (auto* action : swatches_) action->setChecked(false);
    }
    void setHighlightArmed(bool enabled) {
        highlightArmed_ = enabled;
        syncSwatches();
    }
    void armHighlighter(const QColor& next) {
        if (!next.isValid() || !canAnnotate()) return;
        // Do not clear the existing dragged-text coordinates before applying.
        // Only the native PDF text selection can designate the target area.
        if (textBox_->isChecked()) textBox_->setChecked(false);
        selectText();
        if (!checked("actionSelectText")) return;
        eraserArmed_ = false;
        color_ = next;
        QSettings().setValue(QStringLiteral("annotations/highlightColor"), color_.name(QColor::HexRgb));
        setHighlightArmed(selectionPage_ >= 0);
        if (highlightArmed_) applyHighlight();
        setHighlightArmed(false);
        selectText(); // Remain in ordinary native text selection after the click.
    }
    void armEraser() {
        if (!canAnnotate()) return;
        if (textBox_->isChecked()) textBox_->setChecked(false);
        selectText();
        if (!checked("actionSelectText")) return;
        setHighlightArmed(false);
        eraserArmed_ = selectionPage_ >= 0;
        if (eraserArmed_) eraseSelectedHighlights();
        eraserArmed_ = false;
        eraser_->setChecked(false);
        selectText();
    }
    bool checked(const char* name) const { auto* a = nativeAction(window_, name); return a && a->isChecked(); }
    // Match the upstream PDF4QT native tool security gate. A custom action
    // must never bypass PDF permission flags even if text selection works.
    bool canAnnotate() const {
        auto* c = window_.getProgramController();
        return c && c->getDocument() && c->getPdfWidget() &&
            c->getPdfWidget()->getAnnotationManager() &&
            c->getPdfWidget()->getAnnotationManager()->isModificationAllowed();
    }
    bool annotationMode() const { return checked("actionCreateTextHighlight") || checked("actionStickyNoteComment") || checked("actionDeleteAnnotation") || textBox_->isChecked(); }
    void clearPendingSelection() {
        selectionPage_ = -1;
        selectionStart_ = {};
        selectionEnd_ = {};
    }
    // Apply the same within-line text-run union to both marker and eraser.
    // PDF4QT can split ordinary words/spaces into multiple quadrilaterals;
    // different run geometry on the two tools used to leave invisible slivers.
    static QList<QRectF> coalesceTextBands(QList<QRectF> fragments) {
        std::sort(fragments.begin(), fragments.end(), [](const QRectF& a, const QRectF& b) {
            if (a.center().y() != b.center().y()) return a.center().y() < b.center().y();
            return a.left() < b.left();
        });
        QList<QRectF> bands;
        for (const QRectF& fragment : fragments) {
            bool merged = false;
            for (QRectF& previous : bands) {
                const qreal h = qMin(previous.height(), fragment.height());
                const qreal gap = qMax(0.0, qMax(previous.left(), fragment.left()) -
                    qMin(previous.right(), fragment.right()));
                if (qAbs(previous.center().y() - fragment.center().y()) <= h * 0.30 &&
                    qAbs(previous.height() - fragment.height()) <= h * 0.40 &&
                    gap <= qMin(28.0, 2.2 * h)) {
                    previous = previous.united(fragment);
                    merged = true;
                    break;
                }
            }
            if (!merged) bands.append(fragment);
        }
        return bands;
    }
    void applyHighlight() {
        if (!highlightArmed_ || selectionPage_ < 0) return;
        auto* c = window_.getProgramController();
        if (!canAnnotate() || !checked("actionSelectText")) { clearPendingSelection(); return; }
        reloadHighlightColor();
        auto* proxy = c->getPdfWidget()->getDrawWidgetProxy();
        auto* selected = c->getToolManager()->getSelectTextTool();
        if (!selected || selected->getSelectedText().trimmed().isEmpty()) { clearPendingSelection(); return; }
        pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(selectionPage_);
        pdf::PDFTextSelection selection = layout.createTextSelection(selectionPage_, selectionStart_, selectionEnd_, color_);
        if (selection.isEmpty()) { clearPendingSelection(); return; }
        pdf::PDFTextLayoutGetter getter = proxy->getTextLayoutCompiler()->getTextLayoutLazy(selectionPage_);
        QPolygonF quads;
        pdf::PDFTextSelectionPainter painter(&selection);
        if (painter.prepareGeometry(selectionPage_, getter, QTransform(), &quads).isEmpty()) { clearPendingSelection(); return; }

        // PDF4QT may return several quads for one visual line (separate PDF
        // text runs/words). Merge only close, horizontal, same-row runs before
        // clipping, so visible word spaces also receive a continuous highlight.
        // This does NOT alter the selected text or bridge across columns.
        QList<QRectF> bands;
        for (qsizetype i = 0; i + 3 < quads.size(); i += 4) {
            QPolygonF quad;
            for (qsizetype j = 0; j < 4; ++j) quad << quads[i + j];
            const QRectF r = quad.boundingRect().normalized();
            if (!r.isValid() || r.width() < 0.5 || r.height() < 0.5) continue;
            // Journal watermarks/stamps are often rotated native PDF text.
            // Never create a full-page annotation on these unrelated glyphs
            // when the user drags across regular horizontal prose.
            if (qAbs(quad[0].y() - quad[1].y()) > 0.6 ||
                qAbs(quad[2].y() - quad[3].y()) > 0.6) continue;
            bands.append(r);
        }
        const QList<QRectF> joined = coalesceTextBands(std::move(bands));

        // Recolor only the selected region. PDF Highlight annotations may
        // cover an entire paragraph in a single /QuadPoints array. Keep the
        // segments outside the new drag in their original annotation/color.
        const auto pageIndex = selectionPage_;
        const auto* page = c->getDocument()->getCatalog()->getPage(pageIndex);
        if (!page) { clearPendingSelection(); return; }
        auto* manager = c->getPdfWidget()->getAnnotationManager();
        const auto existing = manager->getPageAnnotations(pageIndex).annotations;
        struct RecolorEdit { pdf::PDFObjectReference ref; QPolygonF remainder; };
        QList<RecolorEdit> edits;
        QList<QRectF> alreadyTargetColor;
        auto isSameRow = [](const QRectF& a, const QRectF& b) {
            const QRectF overlap = a.intersected(b);
            return a.isValid() && b.isValid() &&
                overlap.height() >= qMin(a.height(), b.height()) * 0.45 &&
                overlap.width() > 0.3;
        };
        auto subtractX = [](const QList<QPair<qreal, qreal>>& segments, qreal lo, qreal hi) {
            QList<QPair<qreal, qreal>> next;
            for (const auto& seg : segments) {
                if (hi <= seg.first || lo >= seg.second) { next.append(seg); continue; }
                if (lo - seg.first >= 0.7) next.append({seg.first, lo});
                if (seg.second - hi >= 0.7) next.append({hi, seg.second});
            }
            return next;
        };
        auto appendRect = [](QPolygonF& output, const QRectF& rect) {
            if (rect.isValid() && rect.width() > 0.7 && rect.height() > 0.7)
                output << rect.topLeft() << rect.topRight()
                       << rect.bottomLeft() << rect.bottomRight();
        };

        for (const auto& item : existing) {
            if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
            const auto* old = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
            if (!old) continue;
            const auto& quads = old->getHiglightArea().getQuadrilaterals();
            const auto components = old->getColor();
            const bool sameColor = components.size() >= 3 &&
                qAbs(components[0] - color_.redF()) < 0.012 &&
                qAbs(components[1] - color_.greenF()) < 0.012 &&
                qAbs(components[2] - color_.blueF()) < 0.012;
            if (quads.empty()) {
                const QRectF oldRect = old->getHiglightArea().getPath().boundingRect();
                bool overlaps = false;
                for (const auto& band : joined)
                    if (isSameRow(oldRect, band)) { overlaps = true; break; }
                if (sameColor && oldRect.isValid()) alreadyTargetColor.append(oldRect);
                // Legacy annotations without QuadPoints cannot safely be split
                // by text position. Never silently stack transparent colors.
                if (overlaps && !sameColor) {
                    clearPendingSelection();
                    QMessageBox::warning(draw_, QStringLiteral("형광펜 색상 교체 제한"),
                        QStringLiteral("기존 PDF 형광펜에 글자 범위 정보(QuadPoints)가 없어 선택한 부분만 교체할 수 없습니다."));
                    return;
                }
                continue;
            }
            QPolygonF retained;
            bool changed = false;
            for (const auto& quad : quads) {
                QPolygonF geometry;
                for (const auto& point : quad) geometry << point;
                if (geometry.size() != 4) continue;
                const QRectF original = geometry.boundingRect().normalized();
                if (sameColor) {
                    alreadyTargetColor.append(original);
                    for (const auto& point : geometry) retained << point;
                    continue;
                }
                QList<QPair<qreal, qreal>> segments{{original.left(), original.right()}};
                const bool rotatedOld = qAbs(geometry[0].y() - geometry[1].y()) > 0.7 ||
                    qAbs(geometry[2].y() - geometry[3].y()) > 0.7;
                for (const QRectF& band : joined) {
                    if (!isSameRow(original, band)) continue;
                    if (rotatedOld) {
                        clearPendingSelection();
                        QMessageBox::warning(draw_, QStringLiteral("형광펜 색상 교체 제한"),
                            QStringLiteral("회전된 기존 형광펜은 선택 영역을 안전하게 분리할 수 없습니다."));
                        return;
                    }
                    segments = subtractX(segments, band.left() - 0.20, band.right() + 0.20);
                    changed = true;
                }
                if (!changed || segments.size() == 1 &&
                    qAbs(segments.front().first - original.left()) < 0.01 &&
                    qAbs(segments.front().second - original.right()) < 0.01) {
                    for (const auto& point : geometry) retained << point;
                } else {
                    for (const auto& segment : segments)
                        appendRect(retained, QRectF(QPointF(segment.first, original.top()),
                            QPointF(segment.second, original.bottom())));
                }
            }
            if (changed) {
                if (!manager->canDeleteAnnotation(item) || !manager->canModifyAnnotation(item)) {
                    clearPendingSelection();
                    QMessageBox::warning(draw_, QStringLiteral("형광펜 수정 불가"),
                        QStringLiteral("수정 권한이 없는 기존 형광펜이 선택 영역에 포함되어 있습니다."));
                    return;
                }
                edits.append({item.annotation->getSelfReference(), retained});
            }
        }
        QPolygonF clean;
        for (const auto& band : joined) {
            QList<QPair<qreal, qreal>> unpainted{{band.left(), band.right()}};
            for (const QRectF& already : alreadyTargetColor) {
                if (!isSameRow(band, already)) continue;
                unpainted = subtractX(unpainted, already.left(), already.right());
                if (unpainted.isEmpty()) break;
            }
            for (const auto& seg : unpainted)
                appendRect(clean, QRectF(QPointF(seg.first, band.top()),
                                        QPointF(seg.second, band.bottom())));
        }
        // Decorative rotated PDF text (e.g. diagonal ARTICLE IN PRESS)
        // must not be treated as part of horizontal prose annotation.
        clearPendingSelection();
        if (clean.isEmpty() && edits.isEmpty()) return;
        pdf::PDFDocumentModifier modifier(c->getDocument());
        for (const auto& edit : edits) {
            if (edit.remainder.isEmpty())
                modifier.getBuilder()->removeAnnotation(page->getPageReference(), edit.ref);
            else {
                modifier.getBuilder()->setAnnotationQuadPoints(edit.ref, edit.remainder);
                modifier.getBuilder()->updateAnnotationAppearanceStreams(edit.ref);
            }
        }
        if (!clean.isEmpty()) {
            const pdf::PDFObjectReference ref = modifier.getBuilder()->createAnnotationHighlight(
                page->getPageReference(), clean, color_);
            // PDF highlight rectangles are FILLED paths. The upstream builder
            // writes /CA (stroke) and /ca (fill) separately into the appearance
            // stream's graphics state. Setting only /CA leaves /ca=1.0, so a
            // fresh highlight renders at full saturation until save/reopen.
            // Keep both at 36%: the on-screen preview must match the saved PDF.
            constexpr pdf::PDFReal kHighlightOpacity = 0.36;
            modifier.getBuilder()->setAnnotationOpacity(ref, kHighlightOpacity);
            modifier.getBuilder()->setAnnotationFillOpacity(ref, kHighlightOpacity);
            modifier.getBuilder()->updateAnnotationAppearanceStreams(ref);
        }
        modifier.markAnnotationsChanged();
        if (modifier.finalize())
            Q_EMIT c->getToolManager()->documentModified(
                pdf::PDFModifiedDocument(modifier.getDocument(), nullptr, modifier.getFlags()));
    }
    void eraseSelectedHighlights() {
        if (!eraserArmed_ || selectionPage_ < 0) return;
        auto* c = window_.getProgramController();
        if (!canAnnotate() || !checked("actionSelectText")) { clearPendingSelection(); return; }
        auto* proxy = c->getPdfWidget()->getDrawWidgetProxy();
        auto* manager = c->getPdfWidget()->getAnnotationManager();
        auto* selected = c->getToolManager()->getSelectTextTool();
        if (!selected || selected->getSelectedText().trimmed().isEmpty()) { clearPendingSelection(); return; }
        pdf::PDFTextLayout layout = proxy->getTextLayoutCompiler()->getTextLayoutLazy(selectionPage_);
        const pdf::PDFTextSelection selection = layout.createTextSelection(
            selectionPage_, selectionStart_, selectionEnd_, color_);
        if (selection.isEmpty()) { clearPendingSelection(); return; }
        pdf::PDFTextLayoutGetter getter = proxy->getTextLayoutCompiler()->getTextLayoutLazy(selectionPage_);
        QPolygonF quads;
        pdf::PDFTextSelectionPainter painter(&selection);
        if (painter.prepareGeometry(selectionPage_, getter, QTransform(), &quads).isEmpty()) {
            clearPendingSelection(); return;
        }
        QPainterPath area;
        QList<QRectF> erasedBands;
        for (qsizetype i = 0; i + 3 < quads.size(); i += 4) {
            QPolygonF quad;
            for (qsizetype j = 0; j < 4; ++j) quad << quads[i + j];
            // Same horizontal-only selection rule as the colored marker.
            // The eraser must not touch rotated watermark annotations.
            if (qAbs(quad[0].y() - quad[1].y()) > 0.7 ||
                qAbs(quad[2].y() - quad[3].y()) > 0.7) continue;
            area.addPolygon(quad); area.closeSubpath();
            const QRectF rect = quad.boundingRect().normalized();
            if (rect.isValid()) erasedBands.append(rect);
        }
        // The highlighter already merged the same text run boundaries before
        // writing QuadPoints. Erasing must use the same union; otherwise a
        // complete drag can leave highlighted inter-word gaps behind.
        erasedBands = coalesceTextBands(std::move(erasedBands));
        const auto pageIndex = selectionPage_;
        clearPendingSelection();
        if (area.isEmpty()) return;
        const auto* page = c->getDocument()->getCatalog()->getPage(pageIndex);
        if (!page) return;
        const auto existing = manager->getPageAnnotations(pageIndex).annotations;
        struct EraseEdit { pdf::PDFObjectReference ref; QPolygonF remainder; };
        QList<EraseEdit> edits;
        for (const auto& item : existing) {
            if (item.annotation->getType() != pdf::AnnotationType::Highlight) continue;
            const auto* marked = dynamic_cast<const pdf::PDFHighlightAnnotation*>(item.annotation.data());
            if (!marked) continue;
            const auto& path = marked->getHiglightArea().getPath();
            if (!area.intersects(path) && !area.contains(path) && !path.contains(area)) continue;
            const auto& oldQuads = marked->getHiglightArea().getQuadrilaterals();
            if (oldQuads.empty()) {
                QMessageBox::warning(draw_, QStringLiteral("형광펜 지우개 제한"),
                    QStringLiteral("기존 형광펜에 QuadPoints 정보가 없어 선택 범위만 안전하게 지울 수 없습니다."));
                return;
            }
            QPolygonF remaining;
            bool changed = false;
            for (const auto& quad : oldQuads) {
                QPolygonF originalShape;
                for (const auto& point : quad) originalShape << point;
                if (originalShape.size() != 4) {
                    QMessageBox::warning(draw_, QStringLiteral("형광펜 지우개 제한"),
                        QStringLiteral("지원하지 않는 PDF 주석 좌표입니다."));
                    return;
                }
                const QRectF original = originalShape.boundingRect().normalized();
                const bool rotatedOld = qAbs(originalShape[0].y() - originalShape[1].y()) > 0.7 ||
                    qAbs(originalShape[2].y() - originalShape[3].y()) > 0.7;
                QList<QPair<qreal, qreal>> remainingX{{original.left(), original.right()}};
                for (const QRectF& erased : erasedBands) {
                    const QRectF overlap = original.intersected(erased);
                    if (overlap.height() < qMin(original.height(), erased.height()) * 0.45 ||
                        overlap.width() < 0.3) continue;
                    if (rotatedOld) {
                        QMessageBox::warning(draw_, QStringLiteral("형광펜 지우개 제한"),
                            QStringLiteral("회전된 글자 영역은 현재 안전하게 부분 삭제할 수 없습니다."));
                        return;
                    }
                    // PDF4QT's drag endpoints represent character hit
                    // positions, while its stored Highlight quads include
                    // full glyph edges. A release at the center of the first
                    // and last glyph may therefore leave 1-4 pt endcaps,
                    // even on the exact same text selection. Snap to the
                    // old quad endpoints only when the selection covers
                    // almost the entire old quad. Central partial erases
                    // continue to retain their unselected text.
                    const qreal snap = qMin(6.0, qMax(0.8, 0.48 * original.height()));
                    const bool fullQuad =
                        overlap.width() >= 0.82 * original.width() &&
                        erased.left() <= original.left() + snap &&
                        erased.right() >= original.right() - snap;
                    if (fullQuad) {
                        remainingX.clear();
                        changed = true;
                        break;
                    }
                    QList<QPair<qreal, qreal>> next;
                    const qreal lo = erased.left() - 0.20, hi = erased.right() + 0.20;
                    for (const auto& interval : remainingX) {
                        if (hi <= interval.first || lo >= interval.second) {
                            next.append(interval); continue;
                        }
                        if (lo - interval.first > 0.7)
                            next.append({interval.first, lo});
                        if (interval.second - hi > 0.7)
                            next.append({hi, interval.second});
                    }
                    remainingX = std::move(next);
                    changed = true;
                }
                if (remainingX.size() == 1 &&
                    qAbs(remainingX.front().first - original.left()) < 0.01 &&
                    qAbs(remainingX.front().second - original.right()) < 0.01) {
                    for (const auto& point : originalShape) remaining << point;
                } else {
                    for (const auto& interval : remainingX) {
                        const QRectF fragment(QPointF(interval.first, original.top()),
                                              QPointF(interval.second, original.bottom()));
                        if (fragment.width() > 0.7 && fragment.height() > 0.7)
                            remaining << fragment.topLeft() << fragment.topRight()
                                      << fragment.bottomLeft() << fragment.bottomRight();
                    }
                }
            }
            if (!changed) continue;
            if (!manager->canDeleteAnnotation(item) || !manager->canModifyAnnotation(item)) {
                QMessageBox::warning(draw_, QStringLiteral("형광펜 지우개 제한"),
                    QStringLiteral("선택 영역에 수정 권한이 없는 형광펜이 포함되어 있습니다."));
                return;
            }
            edits.append({item.annotation->getSelfReference(), remaining});
        }
        if (edits.isEmpty()) return;
        pdf::PDFDocumentModifier modifier(c->getDocument());
        for (const auto& edit : edits) {
            if (edit.remainder.isEmpty())
                modifier.getBuilder()->removeAnnotation(page->getPageReference(), edit.ref);
            else {
                modifier.getBuilder()->setAnnotationQuadPoints(edit.ref, edit.remainder);
                modifier.getBuilder()->updateAnnotationAppearanceStreams(edit.ref);
            }
        }
        modifier.markAnnotationsChanged();
        if (modifier.finalize())
            Q_EMIT c->getToolManager()->documentModified(
                pdf::PDFModifiedDocument(modifier.getDocument(), nullptr, modifier.getFlags()));
    }
    void startVerticalAutoscroll(const QPoint& point) {
        auto* c = window_.getProgramController();
        if (!c || !c->getDocument() || !draw_->isVisible() || !c->getPdfWidget()) return;
        auto* scroll = c->getPdfWidget()->getVerticalScrollbar();
        if (!scroll || scroll->maximum() <= scroll->minimum()) return;
        scrollOrigin_ = draw_->mapToGlobal(point);
        // Avoid constructing a child overlay during native shell startup.
        if (!autoscrollMarker_) autoscrollMarker_ = new VerticalAutoscrollMarker(draw_);
        autoscrollMarker_->move(point - QPoint(18, 24));
        autoscrollMarker_->show();
        autoscrollMarker_->raise();
        scrollRemainder_ = 0.0;
        autoscrollActive_ = true;
        draw_->setCursor(Qt::SizeVerCursor);
        autoscrollTimer_.start();
    }
    void stopVerticalAutoscroll() {
        if (!autoscrollActive_) return;
        autoscrollActive_ = false;
        autoscrollTimer_.stop();
        if (autoscrollMarker_) autoscrollMarker_->hide();
        draw_->unsetCursor();
    }
    void tickVerticalAutoscroll() {
        auto* c = window_.getProgramController();
        if (!autoscrollActive_ || !draw_->isVisible() || !c || !c->getDocument()) {
            stopVerticalAutoscroll(); return;
        }
        auto* scroll = c->getPdfWidget()->getVerticalScrollbar();
        if (!scroll) { stopVerticalAutoscroll(); return; }
        const int displacement = QCursor::pos().y() - scrollOrigin_.y();
        const int distance = qMax(0, qAbs(displacement) - 13);
        if (!distance) return;
        // Continuous up/down auto-scroll, with a dead zone and smooth
        // acceleration. Bound per-tick work so expensive SI pages stay usable.
        const double pixels = qMin(100.0, 1.0 + double(distance * distance) / 190.0);
        scrollRemainder_ += displacement > 0 ? pixels : -pixels;
        const int move = int(scrollRemainder_);
        scrollRemainder_ -= move;
        if (move) scroll->setValue(qBound(scroll->minimum(), scroll->value() + move, scroll->maximum()));
    }
    void createTextBox(const QPoint& from, const QPoint& to) {
        if (!canAnnotate()) return;
        auto* c = window_.getProgramController();
        const auto* originalDocument = c->getDocument();
        auto* proxy = c->getPdfWidget()->getDrawWidgetProxy();
        QPointF start, end;
        const auto pageIndex = proxy->getPageUnderPoint(from, &start);
        if (!c->getDocument() || pageIndex < 0 || proxy->getPageUnderPoint(to, &end) != pageIndex) return;
        QRectF rect(start, end); rect = rect.normalized();
        if (rect.width() < 8 || rect.height() < 8) {
            // Single-click creates a readable default-sized FreeText, but the
            // click may be close to the PDF page edge. Keep the entire box
            // inside the page's crop bounds instead of leaving its edit target
            // outside the visible sheet (e.g. a 300x220 synthetic page).
            const auto page = c->getDocument()->getCatalog()->getPage(pageIndex);
            if (!page) return;
            const QRectF crop = page->getCropBox().normalized();
            if (crop.width() < 8 || crop.height() < 8) return;
            rect = QRectF(start, QSizeF(qMin(180.0, crop.width()), qMin(68.0, crop.height())));
            rect.moveLeft(qBound(crop.left(), rect.left(), crop.right() - rect.width()));
            rect.moveTop(qBound(crop.top(), rect.top(), crop.bottom() - rect.height()));
        }
        QDialog dialog(draw_);
        dialog.setObjectName(QStringLiteral("LunaFreeTextEditor"));
        dialog.setWindowTitle(QStringLiteral("페이지 메모 상자"));
        dialog.setMinimumWidth(430);
        QVBoxLayout root(&dialog);
        QPlainTextEdit input(&dialog);
        input.setObjectName(QStringLiteral("LunaFreeTextContents"));
        input.setPlaceholderText(QStringLiteral("PDF 위에 표시할 메모를 입력하세요."));
        input.setMinimumHeight(125);
        root.addWidget(&input);
        QFormLayout settings;
        QFontComboBox family(&dialog);
        family.setObjectName(QStringLiteral("LunaFreeTextFont"));
        family.setCurrentFont(QFont(QStringLiteral("Helvetica")));
        QDoubleSpinBox size(&dialog);
        size.setObjectName(QStringLiteral("LunaFreeTextSize"));
        size.setRange(6.0, 72.0); size.setValue(11.0); size.setSuffix(QStringLiteral(" pt"));
        settings.addRow(QStringLiteral("글꼴"), &family);
        settings.addRow(QStringLiteral("크기"), &size);
        root.addLayout(&settings);
        QLabel transparent(QStringLiteral("배경: 투명 · PDF 표준 FreeText 주석으로 저장"), &dialog);
        root.addWidget(&transparent);
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        root.addWidget(&buttons);
        connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        input.setFocus();
        if (dialog.exec() != QDialog::Accepted || input.toPlainText().trimmed().isEmpty()) return;
        // A document/tab could have closed during a modal edit. Never write to
        // an unrelated PDF when the editor session has changed.
        if (!canAnnotate() || c->getDocument() != originalDocument ||
            pageIndex >= c->getDocument()->getCatalog()->getPageCount()) return;
        pdf::PDFFreeTextStyle style;
        style.fontFamily = family.currentFont().family();
        style.fontSize = size.value();
        style.textColor = Qt::black;
        style.textAlignment = Qt::AlignLeft | Qt::AlignTop;
        pdf::PDFDocumentModifier modifier(c->getDocument());
        const auto page = c->getDocument()->getCatalog()->getPage(pageIndex);
        modifier.getBuilder()->createAnnotationFreeText(page->getPageReference(), rect,
            QStringLiteral("LUNA Library"), QString(), input.toPlainText(), style, false);
        modifier.markAnnotationsChanged();
        if (modifier.finalize())
            Q_EMIT c->getToolManager()->documentModified(pdf::PDFModifiedDocument(modifier.getDocument(), nullptr, modifier.getFlags()));
    }
    // Double-click edits only LUNA's on-page FreeText content. Native single
    // click and drag stay untouched so handles, resize and move still work.
    bool editTextBoxAt(const QPoint& position) {
        if (!canAnnotate()) return false;
        auto* c = window_.getProgramController();
        auto* widget = c->getPdfWidget();
        auto* manager = widget->getAnnotationManager();
        const auto snapshot = widget->getDrawWidgetProxy()->getSnapshot();
        for (const auto& page : snapshot.items) {
            const auto& items = manager->getPageAnnotations(page.pageIndex).annotations;
            for (auto it = items.rbegin(); it != items.rend(); ++it) {
                const auto& item = *it;
                if (item.annotation->getType() != pdf::AnnotationType::FreeText ||
                    !manager->isAnnotationSelectable(item)) continue;
                QRectF rect = item.annotation->getRectangle();
                const auto matrix = manager->prepareTransformations(page.pageToDeviceMatrix,
                    widget, item.annotation->getEffectiveFlags(),
                    c->getDocument()->getCatalog()->getPage(page.pageIndex), rect);
                if (!matrix.mapRect(rect).contains(position)) continue;
                if (!manager->canModifyAnnotation(item)) return false;
                const auto annotationRef = item.annotation->getSelfReference();
                const QString existing = item.annotation->getContents();
                const auto* originalDocument = c->getDocument();
                QDialog dialog(draw_);
                dialog.setObjectName(QStringLiteral("LunaFreeTextEditDialog"));
                dialog.setWindowTitle(QStringLiteral("메모 상자 수정"));
                dialog.setMinimumWidth(420);
                QVBoxLayout root(&dialog);
                QPlainTextEdit input(&dialog);
                input.setObjectName(QStringLiteral("LunaFreeTextEditContents"));
                input.setPlainText(existing);
                input.setMinimumHeight(125);
                root.addWidget(&input);
                QCheckBox changeFont(QStringLiteral("글꼴·크기도 변경"), &dialog);
                root.addWidget(&changeFont);
                QFormLayout settings;
                QFontComboBox family(&dialog);
                family.setObjectName(QStringLiteral("LunaFreeTextEditFont"));
                family.setCurrentFont(QFont(QStringLiteral("Helvetica")));
                QDoubleSpinBox size(&dialog);
                size.setObjectName(QStringLiteral("LunaFreeTextEditSize"));
                size.setRange(6.0, 72.0); size.setValue(11.0);
                family.setEnabled(false); size.setEnabled(false);
                connect(&changeFont, &QCheckBox::toggled, &family, &QWidget::setEnabled);
                connect(&changeFont, &QCheckBox::toggled, &size, &QWidget::setEnabled);
                settings.addRow(QStringLiteral("글꼴"), &family);
                settings.addRow(QStringLiteral("크기 (pt)"), &size);
                root.addLayout(&settings);
                QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
                root.addWidget(&buttons);
                connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
                connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
                input.setFocus();
                if (dialog.exec() != QDialog::Accepted) return true;
                if (!canAnnotate() || c->getDocument() != originalDocument) return true;
                const QString nextText = input.toPlainText();
                if (nextText == existing && !changeFont.isChecked()) return true;
                // Validate the annotation still belongs to this live PDF.
                bool found = false;
                for (const auto& candidate : manager->getPageAnnotations(page.pageIndex).annotations)
                    if (candidate.annotation->getSelfReference() == annotationRef &&
                        candidate.annotation->getType() == pdf::AnnotationType::FreeText &&
                        manager->canModifyAnnotation(candidate)) { found = true; break; }
                if (!found) return true;
                pdf::PDFDocumentModifier modifier(c->getDocument());
                modifier.getBuilder()->setAnnotationContents(annotationRef, nextText);
                if (changeFont.isChecked()) {
                    pdf::PDFFreeTextStyle style;
                    style.fontFamily = family.currentFont().family();
                    style.fontSize = size.value();
                    style.textAlignment = Qt::AlignLeft | Qt::AlignTop;
                    modifier.getBuilder()->setFreeTextAnnotationStyle(annotationRef, style);
                }
                modifier.getBuilder()->updateAnnotationAppearanceStreams(annotationRef);
                modifier.markAnnotationsChanged();
                if (modifier.finalize())
                    Q_EMIT c->getToolManager()->documentModified(
                        pdf::PDFModifiedDocument(modifier.getDocument(), nullptr, modifier.getFlags()));
                return true;
            }
        }
        return false;
    }
    void selectText() {
        if (auto* action = nativeAction(window_, "actionSelectText"))
            if (action->isEnabled() && !action->isChecked()) action->trigger();
    }
    pdf::PDFObjectReference hit(QPoint point, bool deleting, bool* editable) {
        auto* c = window_.getProgramController();
        if (!c->getDocument()) return {};
        auto* widget = c->getPdfWidget(); auto* manager = widget->getAnnotationManager();
        const auto snapshot = widget->getDrawWidgetProxy()->getSnapshot();
        for (const auto& page : snapshot.items) {
            const auto& annotations = manager->getPageAnnotations(page.pageIndex).annotations;
            for (auto it = annotations.rbegin(); it != annotations.rend(); ++it) {
                const auto& item = *it;
                if (deleting ? !manager->canDeleteAnnotation(item) :
                    (item.annotation->getType() != pdf::AnnotationType::Text ||
                     !manager->isAnnotationSelectable(item))) continue;
                QRectF rectangle = item.annotation->getRectangle();
                const auto matrix = manager->prepareTransformations(page.pageToDeviceMatrix, widget,
                    item.annotation->getEffectiveFlags(), c->getDocument()->getCatalog()->getPage(page.pageIndex), rectangle);
                if (matrix.mapRect(rectangle).contains(point)) {
                    *editable = manager->canModifyAnnotation(item);
                    return item.annotation->getSelfReference();
                }
            }
        }
        return {};
    }
    // Text-selection mode owns regular glyph drags. A FreeText rectangle
    // uses a LUNA-local preview and PDF4QT's *document* mutation API instead
    // of forwarding synthetic mouse gestures into the native drag-and-drop
    // event loop (which can block on Windows).
    void cancelTextBoxDrag() {
        draggingTextBox_ = false;
        boxReference_ = {};
        boxDocument_ = nullptr;
        if (boxPreview_) boxPreview_->hide();
        draw_->unsetCursor();
    }
    QRectF previewTextBox(const QPoint& to) const {
        QRectF device = boxDeviceRect_;
        if (boxHandle_ == 0) {
            device.translate(to - boxStart_);
        } else {
            if (boxHandle_ & 1) device.setLeft(to.x());
            if (boxHandle_ & 2) device.setRight(to.x());
            if (boxHandle_ & 4) device.setTop(to.y());
            if (boxHandle_ & 8) device.setBottom(to.y());
            if (device.width() < 12 || device.height() < 12) return {};
        }
        return device.normalized();
    }
    bool beginTextBoxDrag(QMouseEvent* event) {
        if (event->button() != Qt::LeftButton || !checked("actionSelectText") ||
            !canAnnotate() || textBox_->isChecked()) return false;
        auto* c = window_.getProgramController();
        auto* widget = c->getPdfWidget();
        auto* manager = widget->getAnnotationManager();
        const auto snapshot = widget->getDrawWidgetProxy()->getSnapshot();
        for (const auto& page : snapshot.items) {
            const auto* pdfPage = c->getDocument()->getCatalog()->getPage(page.pageIndex);
            if (!pdfPage) continue;
            const auto& items = manager->getPageAnnotations(page.pageIndex).annotations;
            for (auto it = items.rbegin(); it != items.rend(); ++it) {
                const auto& item = *it;
                if (item.annotation->getType() != pdf::AnnotationType::FreeText ||
                    !manager->isAnnotationSelectable(item) ||
                    !manager->canModifyAnnotation(item)) continue;
                QRectF rect = item.annotation->getRectangle().normalized();
                const auto matrix = manager->prepareTransformations(
                    page.pageToDeviceMatrix, widget, item.annotation->getEffectiveFlags(),
                    pdfPage, rect);
                const QRectF device = matrix.mapRect(rect).normalized();
                const bool selected = manager->isAnnotationSelected(item.annotation->getSelfReference());
                if (!device.adjusted(selected ? -10 : 0, selected ? -10 : 0,
                                     selected ? 10 : 0, selected ? 10 : 0).contains(event->pos()))
                    continue;
                // A new click moves the note. Only an already-selected box
                // exposes resizing from its corners (PPT-like behavior).
                int handle = 0;
                if (selected) {
                    const QPointF p = event->position();
                    const qreal edge = 10.0;
                    if (qAbs(p.x() - device.left()) <= edge) handle |= 1;
                    else if (qAbs(p.x() - device.right()) <= edge) handle |= 2;
                    if (qAbs(p.y() - device.top()) <= edge) handle |= 4;
                    else if (qAbs(p.y() - device.bottom()) <= edge) handle |= 8;
                    if ((handle & 3) == 0 || (handle & 12) == 0) handle = 0;
                }
                clearPendingSelection();
                target_ = {};
                boxDocument_ = c->getDocument();
                boxReference_ = item.annotation->getSelfReference();
                boxPage_ = page.pageIndex;
                boxStart_ = event->pos();
                boxDeviceRect_ = device;
                boxPageToDevice_ = matrix;
                boxHandle_ = handle;
                manager->selectAnnotation(boxReference_, true);
                if (!boxPreview_) {
                    boxPreview_ = new QRubberBand(QRubberBand::Rectangle, draw_);
                    boxPreview_->setAttribute(Qt::WA_TransparentForMouseEvents);
                }
                boxPreview_->setGeometry(device.toAlignedRect());
                boxPreview_->hide();
                draw_->setCursor(handle ? Qt::SizeFDiagCursor : Qt::SizeAllCursor);
                draggingTextBox_ = true;
                return true;
            }
        }
        if (manager->hasSelection()) manager->clearSelection();
        return false;
    }
    void finishTextBoxDrag(const QPoint& to) {
        if (!draggingTextBox_) return;
        const bool moved = (to - boxStart_).manhattanLength() >= QApplication::startDragDistance();
        const auto document = boxDocument_;
        const auto annotation = boxReference_;
        const auto matrix = boxPageToDevice_;
        const QRectF original = boxDeviceRect_;
        const int handle = boxHandle_;
        const QPoint start = boxStart_;
        const pdf::PDFInteger pageIndex = boxPage_;
        cancelTextBoxDrag();
        if (!moved) return; // Click only selects the FreeText rectangle.
        auto* c = window_.getProgramController();
        if (!canAnnotate() || c->getDocument() != document) return;
        const auto* pdfPage = c->getDocument()->getCatalog()->getPage(pageIndex);
        if (!pdfPage) return;
        bool invertible = false;
        const auto inverse = matrix.inverted(&invertible);
        if (!invertible) return;
        QRectF device = original;
        if (handle == 0) {
            device.translate(to - start);
        } else {
            if (handle & 1) device.setLeft(to.x());
            if (handle & 2) device.setRight(to.x());
            if (handle & 4) device.setTop(to.y());
            if (handle & 8) device.setBottom(to.y());
            if (device.width() < 12 || device.height() < 12) return;
        }
        QRectF pageRect = inverse.mapRect(device).normalized();
        const QRectF crop = pdfPage->getCropBox().normalized();
        if (pageRect.width() < 8 || pageRect.height() < 8 ||
            pageRect.width() > crop.width() || pageRect.height() > crop.height()) return;
        if (handle == 0) {
            pageRect.moveLeft(qBound(crop.left(), pageRect.left(), crop.right() - pageRect.width()));
            pageRect.moveTop(qBound(crop.top(), pageRect.top(), crop.bottom() - pageRect.height()));
        } else {
            pageRect = pageRect.intersected(crop);
            if (pageRect.width() < 8 || pageRect.height() < 8) return;
        }
        // Validate the annotation reference still exists on the active page.
        auto* manager = c->getPdfWidget()->getAnnotationManager();
        bool found = false;
        for (const auto& item : manager->getPageAnnotations(pageIndex).annotations)
            if (item.annotation->getSelfReference() == annotation &&
                item.annotation->getType() == pdf::AnnotationType::FreeText &&
                manager->canModifyAnnotation(item)) { found = true; break; }
        if (found && manager->setAnnotationRectangle(annotation, pageRect))
            manager->selectAnnotation(annotation, true); // Keep handles visible after moving.
    }
    bool popupSelectedText(const QPoint& globalPos) {
        auto* controller = window_.getProgramController();
        auto* tools = controller ? controller->getToolManager() : nullptr;
        auto* select = tools ? tools->getSelectTextTool() : nullptr;
        if (!select || tools->getActiveTool() != select) return false;
        // Native PDF4QT checks CopyContent permission in getSelectedText().
        // Do not source either command from raw glyphs or stale clipboard data.
        const QString selected = select->getSelectedText();
        if (selected.trimmed().isEmpty()) return false;
        if (selectionMenu_ && selectionMenu_->isVisible()) return true;
        auto* menu = new QMenu(draw_);
        selectionMenu_ = menu;
        menu->setObjectName(QStringLiteral("LunaPdfSelectionMenu"));
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        auto* copy = menu->addAction(QStringLiteral("복사"));
        copy->setObjectName(QStringLiteral("LunaPdfSelectionCopy"));
        connect(copy, &QAction::triggered, menu, [selected] {
            QApplication::clipboard()->setText(selected, QClipboard::Clipboard);
        });
        auto* search = menu->addAction(QStringLiteral("Chrome으로 검색"));
        search->setObjectName(QStringLiteral("LunaPdfSelectionChromeSearch"));
        search->setData(selectionSearchUrl(selected));
        connect(search, &QAction::triggered, menu, [this, search] {
            const QUrl url = search->data().toUrl();
            if (url.isEmpty()) {
                QMessageBox::information(&window_, QStringLiteral("Chrome으로 검색"),
                    QStringLiteral("선택한 글이 너무 길어요. 검색할 부분만 다시 선택해 주세요."));
                return;
            }
            const QString chrome = chromeExecutable();
            if (chrome.isEmpty() || !QProcess::startDetached(chrome, {url.toString(QUrl::FullyEncoded)}))
                QMessageBox::information(&window_, QStringLiteral("Chrome으로 검색"),
                    QStringLiteral("Google Chrome을 열 수 없어요. 설치 상태를 확인해 주세요."));
        });
        menu->popup(globalPos);
        return true;
    }
    // In reading mode the selection tool can receive the click before the
    // native annotation manager. Route only plain local GoTo clicks; keep
    // the native press/release pair intact so selecting link text still works.
    void followDocumentLink(QPoint from, QPoint to, pdf::PDFInteger pageIndex) {
        auto* controller = window_.getProgramController();
        auto* widget = controller->getPdfWidget();
        auto* proxy = widget->getDrawWidgetProxy();
        const auto* document = controller->getDocument();
        if (!document || pageIndex < 0 || proxy->getPageUnderPoint(to, nullptr) != pageIndex) return;
        const auto snapshot = proxy->getSnapshot();
        const auto* page = snapshot.getPageSnapshot(pageIndex);
        if (!page) return;
        const auto& annotations = widget->getAnnotationManager()->getPageAnnotations(pageIndex).annotations;
        for (auto it = annotations.rbegin(); it != annotations.rend(); ++it) {
            const auto* link = dynamic_cast<const pdf::PDFLinkAnnotation*>(it->annotation.data());
            if (!link) continue;
            const auto region = page->pageToDeviceMatrix.map(link->getActivationRegion().getPath());
            if (!region.contains(from) || !region.contains(to)) continue;
            const auto* action = dynamic_cast<const pdf::PDFActionGoTo*>(link->getAction());
            if (!action) return; // Do not run external, script, or chained PDF actions.
            auto destination = action->getDestination();
            if (destination.getDestinationType() == pdf::DestinationType::Named) {
                const auto* named = document->getCatalog()->getNamedDestination(destination.getName());
                if (!named) return;
                destination = *named;
            }
            if (destination.getDestinationType() == pdf::DestinationType::Invalid ||
                destination.getDestinationType() == pdf::DestinationType::Named) return;
            QTimer::singleShot(0, this, [this, document, destination] {
                auto* active = window_.getProgramController();
                if (active->getDocument() == document && draw_->isVisible())
                    active->getPdfWidget()->getDrawWidgetProxy()->goToDestination(destination);
            });
            return;
        }
    }
    bool eventFilter(QObject* object, QEvent* event) override {
        // Handle only the PDF draw widget; never steal mouse/key events
        // globally from the native tab shell, toolbar, menus or QDialogs.
        if (object != draw_) return false;
        if (event->type() == QEvent::MouseMove && selectionPage_ >= 0) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->buttons().testFlag(Qt::LeftButton) &&
                (mouse->pos() - press_).manhattanLength() >= QApplication::startDragDistance())
                selectionCrossedDragThreshold_ = true;
        }
        if (autoscrollActive_) {
            if (event->type() == QEvent::KeyPress &&
                static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
                stopVerticalAutoscroll();
            if (event->type() == QEvent::MouseButtonPress ||
                event->type() == QEvent::MouseButtonDblClick) {
                const auto* mouse = static_cast<QMouseEvent*>(event);
                stopVerticalAutoscroll();
                if (mouse->button() == Qt::MiddleButton) return true;
            }
        }
        if (draggingTextBox_) {
            if (event->type() == QEvent::MouseMove) {
                const QPoint to = static_cast<QMouseEvent*>(event)->pos();
                const QRectF next = previewTextBox(to);
                if (boxPreview_) {
                    if (next.isValid() &&
                        (to - boxStart_).manhattanLength() >= QApplication::startDragDistance()) {
                        boxPreview_->setGeometry(next.toAlignedRect());
                        boxPreview_->show();
                    } else boxPreview_->hide();
                }
                return true;
            }
            if (event->type() == QEvent::MouseButtonRelease &&
                static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
                finishTextBoxDrag(static_cast<QMouseEvent*>(event)->pos());
                return true;
            }
            if (event->type() == QEvent::KeyPress &&
                static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
                cancelTextBoxDrag();
                return true;
            }
        }
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::MiddleButton) {
                startVerticalAutoscroll(mouse->pos());
                return true; // Prevent PDF4QT's native four-way hand-panning.
            }
        }
        if (event->type() == QEvent::MouseButtonRelease &&
            static_cast<QMouseEvent*>(event)->button() == Qt::MiddleButton)
            return true;
        if (event->type() == QEvent::MouseButtonPress && !textBox_->isChecked()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::RightButton &&
                popupSelectedText(mouse->globalPosition().toPoint())) return true;
        }
        if (event->type() == QEvent::ContextMenu && !textBox_->isChecked()) {
            auto* context = static_cast<QContextMenuEvent*>(event);
            if (context->reason() == QContextMenuEvent::Keyboard &&
                popupSelectedText(draw_->mapToGlobal(draw_->rect().center()))) return true;
            if (selectionMenu_ && selectionMenu_->isVisible()) return true;
        }
        if (event->type() == QEvent::MouseButtonDblClick && checked("actionSelectText") &&
            !textBox_->isChecked()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton && editTextBoxAt(mouse->pos()))
                return true;
        }
        if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            target_ = {}; clearPendingSelection(); textBox_->setChecked(false);
            setHighlightArmed(false);
            eraserArmed_ = false; eraser_->setChecked(false);
            selectText(); return false;
        }
        if (textBox_->isChecked()) {
            if (event->type() == QEvent::MouseButtonPress) {
                auto* mouse = static_cast<QMouseEvent*>(event);
                if (mouse->button() != Qt::LeftButton) return false;
                press_ = mouse->pos(); drawingBox_ = true;
                rubber_->setGeometry(QRect(press_, QSize())); rubber_->show(); return true;
            }
            if (event->type() == QEvent::MouseMove && drawingBox_) {
                rubber_->setGeometry(QRect(press_, static_cast<QMouseEvent*>(event)->pos()).normalized()); return true;
            }
            if (event->type() == QEvent::MouseButtonRelease && drawingBox_) {
                auto* mouse = static_cast<QMouseEvent*>(event);
                if (mouse->button() != Qt::LeftButton) return true;
                const auto from = press_, to = mouse->pos();
                drawingBox_ = false; rubber_->hide(); textBox_->setChecked(false);
                createTextBox(from, to);
                selectText(); return true;
            }
        }
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (beginTextBoxDrag(mouse)) return true;
            target_ = {};
            if (mouse->button() != Qt::LeftButton) return false;
            clearPendingSelection();
            deleting_ = checked("actionDeleteAnnotation");
            if (!checked("actionSelectText") && !deleting_) return false;
            target_ = hit(mouse->pos(), deleting_, &editable_);
            press_ = mouse->pos();
            if (target_.isValid()) return true;
            if (!deleting_ && checked("actionSelectText")) {
                auto* proxy = window_.getProgramController()->getPdfWidget()->getDrawWidgetProxy();
                selectionCrossedDragThreshold_ = false;
                selectionPage_ = proxy->getPageUnderPoint(press_, &selectionStart_);
            }
            return false;
        }
        if (event->type() == QEvent::MouseButtonRelease && !target_.isValid() &&
            selectionPage_ >= 0 && checked("actionSelectText")) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            QPointF end;
            auto* proxy = window_.getProgramController()->getPdfWidget()->getDrawWidgetProxy();
            if (mouse->button() != Qt::LeftButton) return false;
            const bool good = (mouse->pos() - press_).manhattanLength() >= QApplication::startDragDistance() &&
                proxy->getPageUnderPoint(mouse->pos(), &end) == selectionPage_;
            if (!good) {
                if (!highlightArmed_ && !eraserArmed_ && !selectionCrossedDragThreshold_ &&
                    mouse->modifiers() == Qt::NoModifier &&
                    (mouse->pos() - press_).manhattanLength() < QApplication::startDragDistance())
                    followDocumentLink(press_, mouse->pos(), selectionPage_);
                clearPendingSelection();
            }
            else {
                // Remember the dragged native range. Do NOT modify the PDF on
                // mouse release. The subsequent highlighter/eraser click
                // performs one annotation operation on this exact selection.
                selectionEnd_ = end;
            }
            return false; // Native text-selection tool must receive the release.
        }
        if (event->type() == QEvent::MouseButtonRelease && target_.isValid()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            const auto reference = target_; target_ = {};
            if (mouse->button() != Qt::LeftButton || (mouse->pos() - press_).manhattanLength() >= QApplication::startDragDistance()) return true;
            if (!checked(deleting_ ? "actionDeleteAnnotation" : "actionSelectText")) return true;
            auto* c = window_.getProgramController(); auto* manager = c->getPdfWidget()->getAnnotationManager();
            manager->selectAnnotation(reference, true);
            if (deleting_) { manager->deleteSelectedAnnotations(); selectText(); return true; }
            // Native note popup plus a route to its existing annotation editor.
            struct PopupState { bool waiting = true; bool edit = false; };
            auto state = std::make_shared<PopupState>();
            QTimer::singleShot(0, this, [this, state] {
                if (!state->waiting) return;
                auto* popup = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!popup) popup = qobject_cast<QDialog*>(QApplication::activePopupWidget());
                if (!popup || popup->parentWidget() != draw_ || !popup->windowFlags().testFlag(Qt::Popup) || !popup->layout()) return;
                auto* button = new QPushButton(QStringLiteral("메모 편집…"), popup);
                button->setObjectName(QStringLiteral("LunaEditNote")); button->setEnabled(editable_);
                popup->layout()->addWidget(button);
                connect(button, &QPushButton::clicked, popup, [popup, state] { state->edit = true; popup->accept(); });
                popup->adjustSize();
            });
            QMouseEvent open(QEvent::MouseButtonDblClick, mouse->position(), mouse->globalPosition(),
                             Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            open.ignore(); manager->mouseDoubleClickEvent(draw_, &open);
            state->waiting = false;
            if (state->edit) {
                c->getToolManager()->setActiveTool(nullptr);
                manager->selectAnnotation(reference, true);
                QKeyEvent key(QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier);
                manager->keyPressEvent(draw_, &key);
            }
            manager->clearSelection(); selectText(); return true;
        }
        return false;
    }
    pdfviewer::PDFEditorMainWindow& window_;
    QWidget* draw_ = nullptr;
    pdf::PDFObjectReference target_;
    QPoint press_;
    bool deleting_ = false, editable_ = false, drawingBox_ = false, draggingTextBox_ = false;
    QRubberBand* boxPreview_ = nullptr;
    const pdf::PDFDocument* boxDocument_ = nullptr;
    pdf::PDFObjectReference boxReference_;
    pdf::PDFInteger boxPage_ = -1;
    QRectF boxDeviceRect_;
    QTransform boxPageToDevice_;
    QPoint boxStart_;
    int boxHandle_ = 0;
    bool selectionCrossedDragThreshold_ = false;
    bool highlightArmed_ = false;
    bool eraserArmed_ = false;
    QString lastDocumentSource_;
    QAction* eraser_ = nullptr;
    QAction* chooseColor_ = nullptr;
    QList<QAction*> swatches_;
    QAction* customSwatch_ = nullptr;
    QWidget* autoscrollMarker_ = nullptr;
    QTimer autoscrollTimer_;
    QPoint scrollOrigin_;
    bool autoscrollActive_ = false;
    double scrollRemainder_ = 0.0;
    QColor color_ = QColor(255, 224, 73);
    QAction* textBox_ = nullptr;
    QRubberBand* rubber_ = nullptr;
    pdf::PDFInteger selectionPage_ = -1;
    QPointF selectionStart_, selectionEnd_;
    QPointer<QMenu> selectionMenu_;
};

// Shell-owned presentation only. Native QAction ownership and each Editor's
// QWidgetAction/defaultWidget remain in that Editor. Never share a native
// defaultWidget between two QToolBars or reparent a document's toolbar.
// Keep the native spin-box validator and keyboard handling. Its frameless
// editor needs explicit bounds inside the styled, buttonless toolbar field.
class CommonPageInput final : public QSpinBox {
protected:
    bool event(QEvent* event) override {
        const bool handled = QSpinBox::event(event);
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::StyleChange) {
            lineEdit()->setGeometry(rect().adjusted(4, 1, -4, -1));
            lineEdit()->show();
        }
        return handled;
    }
};

class CommonReaderToolbar final : public QObject {
public:
    explicit CommonReaderToolbar(QMainWindow& shell) : QObject(&shell), shell_(shell) {
        setObjectName(QStringLiteral("LunaCommonReaderAdapter"));
        bar_ = new QToolBar(QStringLiteral("읽기"), &shell);
        bar_->setObjectName(QStringLiteral("LunaCommonReaderToolbar"));
        bar_->setMovable(false); bar_->setFloatable(false);
        bar_->setAllowedAreas(Qt::TopToolBarArea);
        bar_->toggleViewAction()->setVisible(false);
        bar_->setToolButtonStyle(Qt::ToolButtonIconOnly); bar_->setIconSize(QSize(21, 21));
        bar_->setFixedHeight(51); // Exact final HTML toolbar height.
        shell.addToolBar(Qt::TopToolBarArea, bar_);
        page_ = new CommonPageInput; page_->setObjectName(QStringLiteral("LunaCommonPage"));
        page_->setButtonSymbols(QAbstractSpinBox::NoButtons); page_->setAlignment(Qt::AlignCenter);
        page_->setFixedWidth(68); page_->setToolTip(QStringLiteral("현재 페이지 / 전체 페이지 · Enter로 이동"));
        page_->setAccessibleName(QStringLiteral("현재 페이지 / 전체 페이지"));
        pageAction_ = new QWidgetAction(bar_); pageAction_->setText(QStringLiteral("페이지 이동")); pageAction_->setDefaultWidget(page_);
        zoom_ = new QComboBox; zoom_->setObjectName(QStringLiteral("LunaCommonZoom"));
        zoom_->setEditable(true); zoom_->setFixedWidth(80);
        zoom_->addItems({QStringLiteral("100%"), QStringLiteral("125%"), QStringLiteral("150%"), QStringLiteral("200%"), QStringLiteral("250%")});
        zoom_->setToolTip(QStringLiteral("PDF 확대 비율 · 직접 입력 가능")); zoom_->setAccessibleName(QStringLiteral("확대 비율"));
        zoomAction_ = new QWidgetAction(bar_); zoomAction_->setText(QStringLiteral("확대 비율")); zoomAction_->setDefaultWidget(zoom_);
        for (auto& separator : separators_) { separator = new QAction(bar_); separator->setSeparator(true); }
        markerMenu_=new QMenu(&shell_);
        markerMenu_->setObjectName(QStringLiteral("LunaPinnedMarkerMenu"));
        for (int i=1;i<=8;++i) {
            auto* choice=markerMenu_->addAction(QString::fromUtf8(kHighlightPresets[i-1].label));
            choice->setObjectName(QStringLiteral("LunaPinnedMarkerChoice%1").arg(i));
            choice->setCheckable(true);
            choice->setIcon(QIcon(new HighlightSwatchIcon(
                QColor(QString::fromLatin1(kHighlightPresets[i-1].value)))));
            connect(choice,&QAction::toggled,this,[this,i](bool enabled) {
                QStringList ids=pinnedMarkerIds();
                const QString id=QString::number(i);
                ids.removeAll(id);
                if (enabled) ids.append(id);
                savePinnedMarkerIds(ids);
                rebuild();
            });
            markerChecks_.append(choice);
        }
        customMarkerCheck_=markerMenu_->addAction(QStringLiteral("사용자 지정 색상 표시"));
        customMarkerCheck_->setObjectName(QStringLiteral("LunaPinnedCustomMarker"));
        customMarkerCheck_->setCheckable(true);
        connect(customMarkerCheck_,&QAction::toggled,this,[this](bool enabled) {
            QStringList ids=pinnedMarkerIds();
            ids.removeAll(QStringLiteral("custom"));
            if (enabled) ids.append(QStringLiteral("custom"));
            savePinnedMarkerIds(ids);
            rebuild();
        });
        markerMenu_->addSeparator();
        auto* chooseCustom=markerMenu_->addAction(QStringLiteral("색상 직접 등록…"));
        chooseCustom->setObjectName(QStringLiteral("LunaRegisterCustomMarker"));
        connect(chooseCustom,&QAction::triggered,this,[this] {
            const QColor previous(QSettings().value(kCustomMarkerKey,QStringLiteral("#FFE049")).toString());
            const QColor color=QColorDialog::getColor(previous,&shell_,QStringLiteral("사용자 지정 형광펜"));
            if (!color.isValid()) return;
            QSettings().setValue(kCustomMarkerKey,color.name(QColor::HexRgb));
            QStringList ids=pinnedMarkerIds();
            if (!ids.contains(QStringLiteral("custom"))) ids.append(QStringLiteral("custom"));
            savePinnedMarkerIds(ids);
            rebuild();
        });
        auto* reset=markerMenu_->addAction(QStringLiteral("기본 색상 3개로 복원"));
        connect(reset,&QAction::triggered,this,[this] {
            savePinnedMarkerIds({QStringLiteral("1"),QStringLiteral("2"),QStringLiteral("3")});
            rebuild();
        });
        connect(markerMenu_,&QMenu::aboutToShow,this,[this] {
            const QStringList ids=pinnedMarkerIds();
            for (int i=0;i<markerChecks_.size();++i) {
                const QSignalBlocker blocked(markerChecks_[i]);
                markerChecks_[i]->setChecked(ids.contains(QString::number(i+1)));
            }
            const QSignalBlocker blocked(customMarkerCheck_);
            customMarkerCheck_->setChecked(ids.contains(QStringLiteral("custom")));
        });
        markerButton_=new QToolButton(bar_);
        markerButton_->setObjectName(QStringLiteral("LunaAddToolbarMarker"));
        markerButton_->setIcon(readerIcon(QStringLiteral("plus")));
        markerButton_->setToolTip(QStringLiteral("툴바 형광펜 색상 추가·숨기기 (PDF 주석 삭제 아님)"));
        markerButton_->setAccessibleName(QStringLiteral("형광펜 색상 추가"));
        markerButton_->setMenu(markerMenu_);
        markerButton_->setPopupMode(QToolButton::InstantPopup);
        markerButton_->setAutoRaise(true);
        markerButton_->setFixedSize(30,32);
        markerButtonAction_=new QWidgetAction(bar_);
        markerButtonAction_->setDefaultWidget(markerButton_);
        spacer_=new QWidget(bar_);
        spacer_->setObjectName(QStringLiteral("LunaToolbarRightSpacer"));
        spacer_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        spacerAction_=new QWidgetAction(bar_);
        spacerAction_->setDefaultWidget(spacer_);
        rightGroup_=new QWidget(bar_);
        rightGroup_->setObjectName(QStringLiteral("LunaToolbarRightActions"));
        auto* rightLayout=new QHBoxLayout(rightGroup_);
        rightLayout->setContentsMargins(0,0,5,0);
        rightLayout->setSpacing(4);
        // The current PDF tab, NOT the highlighted paper-list row, is copied
        // to the currently selected real folder in the library navigation.
        // Keep this immediately LEFT of Search and Print at all window widths.
        copyButton_=new QToolButton(rightGroup_);
        copyButton_->setObjectName(QStringLiteral("LunaRightCopyCurrentPdf"));
        copyButton_->setIcon(readerIcon(QStringLiteral("file-add")));
        copyButton_->setToolTip(QStringLiteral("현재 열린 PDF를 선택한 라이브러리 폴더에 복사 (원본 유지)"));
        copyButton_->setAccessibleName(QStringLiteral("현재 PDF를 선택한 폴더에 복사"));
        searchButton_=new QToolButton(rightGroup_);
        searchButton_->setObjectName(QStringLiteral("LunaRightSearch"));
        searchButton_->setToolTip(QStringLiteral("본문 검색 (Ctrl+F)"));
        printButton_=new QToolButton(rightGroup_);
        printButton_->setObjectName(QStringLiteral("LunaRightPrint"));
        printButton_->setToolTip(QStringLiteral("인쇄 (Ctrl+P)"));
        bookmarkButton_=new QToolButton(rightGroup_);
        bookmarkButton_->setObjectName(QStringLiteral("LunaReaderBookmarks"));
        bookmarkButton_->setIcon(QIcon(QStringLiteral(":/resources/bookmark.svg")));
        bookmarkButton_->setToolTip(QStringLiteral("내 책갈피: 현재 페이지 저장 및 이동"));
        bookmarkButton_->setAccessibleName(QStringLiteral("내 책갈피"));
        bookmarkMenu_=new QMenu(bookmarkButton_);
        bookmarkMenu_->setObjectName(QStringLiteral("LunaReaderBookmarksMenu"));
        // Avoid a native menu indicator: it reserves style-dependent space
        // before the first polish and shifts the icon until the toolbar rebinds.
        connect(bookmarkButton_, &QToolButton::clicked, this, [this] {
            bookmarkMenu_->popup(bookmarkButton_->mapToGlobal(QPoint(0, bookmarkButton_->height())));
        });
        connect(bookmarkMenu_, &QMenu::aboutToShow, this, [this] { populateBookmarks(); });
        rightGroup_->setFixedHeight(34);
        for (auto* button : {bookmarkButton_,copyButton_,searchButton_,printButton_}) {
            button->setAutoRaise(true);
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            button->setFixedSize(32,34);
            button->setIconSize(bar_->iconSize());
            rightLayout->addWidget(button, 0, Qt::AlignVCenter);
        }
        connect(copyButton_, &QToolButton::clicked, this, [this] {
            if (!editor_) return;
            const QString copied = copyCurrentReaderPdfToSelectedFolder(shell_, *editor_);
            if (!copied.isEmpty())
                QToolTip::showText(copyButton_->mapToGlobal(copyButton_->rect().bottomLeft()),
                    QStringLiteral("선택한 폴더에 PDF 복사 완료 · Ctrl+Z로 취소\n%1").arg(copied),
                    copyButton_, copyButton_->rect(), 4000);
        });
        rightGroupAction_=new QWidgetAction(bar_);
        rightGroupAction_->setDefaultWidget(rightGroup_);
        saveStatus_=new QLabel(bar_);
        saveStatus_->setObjectName(QStringLiteral("LunaReaderUnsavedStatus"));
        saveStatus_->setAccessibleName(QStringLiteral("PDF 저장 상태"));
        saveStatus_->setFixedWidth(15);
        saveStatus_->setAlignment(Qt::AlignCenter);
        saveStatus_->setStyleSheet(QStringLiteral("color:#CC713B; font-size:15px;"));
        saveStatusAction_=new QWidgetAction(bar_);
        saveStatusAction_->setDefaultWidget(saveStatus_);
        connect(page_, &QSpinBox::editingFinished, this, [this] {
            if (!editor_ || !page_->isEnabled()) return;
            if (auto* native = editor_->findChild<QSpinBox*>(QStringLiteral("pageNumberSpinBox"))) {
                native->setValue(page_->value());
                // The Editor handler is an ordinary private method, not a
                // meta-object slot. Use the native widget's existing connection.
                native->editingFinished();
            }
        });
        auto commitZoom = [this] {
            if (!editor_ || !zoom_->isEnabled()) return;
            QString value = zoom_->currentText(); value.remove(QLatin1Char('%'));
            bool ok = false; const double percent = value.trimmed().toDouble(&ok);
            if (ok) if (auto* native = editor_->findChild<QDoubleSpinBox*>(QStringLiteral("pageZoomSpinBox"))) {
                native->setValue(qBound(native->minimum(), percent, native->maximum()));
                native->editingFinished();
            }
        };
        // Qt may emit editingFinished again when a tab rebinding clears focus.
        // Only real user edits should commit: otherwise the previously typed
        // zoom (e.g. 150%) can override a PDF's later independent 135% view.
        connect(zoom_->lineEdit(), &QLineEdit::textEdited, this,
                [this](const QString&) { zoomTextDirty_ = true; });
        connect(zoom_, qOverload<int>(&QComboBox::activated), this,
                [this, commitZoom](int) { zoomTextDirty_ = false; commitZoom(); });
        connect(zoom_->lineEdit(), &QLineEdit::editingFinished, this,
                [this, commitZoom] {
                    if (!zoomTextDirty_) return;
                    zoomTextDirty_ = false;
                    commitZoom();
                });
        connect(&poll_, &QTimer::timeout, this, [this] { synchronize(); }); poll_.start(100);
    }
    void bind(pdfviewer::PDFEditorMainWindow& editor) {
        if (!poll_.isActive()) poll_.start(100);
        if (editor_ != &editor) {
            // Avoid applying a focus-out zoom/page edit to the next PDF tab.
            page_->clearFocus(); zoom_->lineEdit()->clearFocus(); zoom_->clearFocus();
            if (editor_) editor_->removeEventFilter(this);
            editor_ = &editor;
            editor.installEventFilter(this);
        }
        rebuild();
        bar_->show();
        synchronize();
    }
    void rebuild() {
        if (!editor_) return;
        for (auto* action : bar_->actions()) bar_->removeAction(action);
        auto add=[this](const char* name) {
            if (auto* action=nativeAction(*editor_,name)) bar_->addAction(action);
        };
        if (auto* open=shell_.findChild<QAction*>(QStringLiteral("LunaOpenDocuments"),
                                                Qt::FindDirectChildrenOnly))
            bar_->addAction(open);
        add("actionSave");
        bar_->addAction(saveStatusAction_);
        add("actionUndo"); add("actionRedo");
        bar_->addAction(separators_[0]);
        add("actionGoToPreviousPage");
        bar_->addAction(pageAction_);
        add("actionGoToNextPage");
        bar_->addAction(separators_[1]);
        add("actionZoom_Out");
        bar_->addAction(zoomAction_);
        add("actionZoom_In");
        bar_->addAction(separators_[2]);
        add("actionSelectText"); add("LunaFreeTextBox"); add("LunaCropThumbnail");
        bar_->addAction(separators_[3]);
        add("LunaEraseSelected");
        const QStringList ids=pinnedMarkerIds();
        for (const QString& id:ids) {
            const QString object=id==QStringLiteral("custom")?
                QStringLiteral("LunaHighlightCustomSwatch"):
                QStringLiteral("LunaHighlightSwatch%1").arg(id);
            if (auto* action=editor_->findChild<QAction*>(object)) {
                if (id==QStringLiteral("custom")) {
                    const QColor color(QSettings().value(kCustomMarkerKey,
                        QStringLiteral("#FFE049")).toString());
                    if (color.isValid()) action->setIcon(QIcon(new HighlightSwatchIcon(color)));
                }
                bar_->addAction(action);
            }
        }
        bar_->addAction(markerButtonAction_);
        // Keep search/print in a fixed trailing group rather than behind
        // the variable-length marker palette. The stretch fills free space.
        bar_->addAction(spacerAction_);
        searchButton_->setDefaultAction(nativeAction(*editor_,"actionFind"));
        printButton_->setDefaultAction(nativeAction(*editor_,"actionPrint"));
        bar_->addAction(rightGroupAction_);
        bar_->show();
        matchTrailingIconPitch();
        // The toolbar can still be awaiting its first parent layout when a
        // document binds. Recheck on the next event turn without tab switching.
        QTimer::singleShot(0, this, [this] { matchTrailingIconPitch(); });
        synchronize();
    }
    void unbind() {
        poll_.stop(); if (editor_) editor_->removeEventFilter(this); editor_.clear();
        for (auto* action : bar_->actions()) bar_->removeAction(action);
    }
private:
    void matchTrailingIconPitch() {
        if (!editor_) return;
        bar_->ensurePolished();
        bar_->layout()->activate();
        auto* selection = bar_->widgetForAction(nativeAction(*editor_,"actionSelectText"));
        auto* note = bar_->widgetForAction(nativeAction(*editor_,"LunaFreeTextBox"));
        int pitch = 40; // 21 px glyph + 14 px padding + 5 px toolbar spacing.
        if (selection && note && selection->isVisible() && note->isVisible()) {
            const auto centerX = [this](QWidget* button) {
                return button->mapTo(bar_,button->rect().center()).x();
            };
            const int measured = centerX(note) - centerX(selection);
            if (measured >= 36 && measured <= 56) pitch = measured;
        }
        auto* layout = rightGroup_->layout();
        const int width = pitch - layout->spacing();
        if (bookmarkButton_->minimumWidth() == width) return;
        for (auto* button : {bookmarkButton_,copyButton_,searchButton_,printButton_})
            button->setFixedWidth(width);
        rightGroup_->updateGeometry();
        bar_->layout()->invalidate();
        bar_->layout()->activate();
        layout->activate();
    }
    QString bookmarkKey() const {
        if (!editor_ || !editor_->getProgramController()->getDocument()) return {};
        const QFileInfo info(editor_->getProgramController()->getOriginalFileName());
        QString path = info.canonicalFilePath();
        if (path.isEmpty()) return {};
#ifdef Q_OS_WIN
        path = path.toCaseFolded();
#endif
        return QStringLiteral("reader/pageBookmarks/") +
            QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
    }
    void populateBookmarks() {
        bookmarkMenu_->clear();
        const QString key = bookmarkKey();
        if (key.isEmpty()) return;
        auto* controller = editor_->getProgramController();
        const auto pageCount = controller->getDocument()->getCatalog()->getPageCount();
        auto* draw = controller->getPdfWidget()->getDrawWidget();
        const auto visible = draw->getCurrentPages();
        const int current = visible.empty() ? -1 : int(visible.front()) + 1;
        QList<int> pages;
        for (const QString& value : QSettings().value(key).toStringList()) {
            bool ok = false;
            const int number = value.toInt(&ok);
            if (ok && number > 0 && number <= pageCount && !pages.contains(number))
                pages.append(number);
        }
        std::sort(pages.begin(), pages.end());
        const bool saved = pages.contains(current);
        auto* toggle = bookmarkMenu_->addAction(saved ? QStringLiteral("현재 페이지 책갈피 삭제") :
                                                        QStringLiteral("현재 페이지 책갈피 추가"));
        toggle->setObjectName(QStringLiteral("LunaBookmarkToggle"));
        toggle->setEnabled(current > 0 && current <= pageCount);
        connect(toggle, &QAction::triggered, this, [this, key, current, pages]() mutable {
            if (bookmarkKey() != key) return;
            if (pages.contains(current)) pages.removeAll(current); else pages.append(current);
            QSettings settings;
            if (pages.isEmpty()) settings.remove(key);
            else {
                QStringList values;
                for (int page : pages) values.append(QString::number(page));
                settings.setValue(key,values);
            }
            settings.sync();
            if (settings.status() != QSettings::NoError)
                QMessageBox::warning(&shell_,QStringLiteral("내 책갈피"),QStringLiteral("책갈피를 저장하지 못했습니다."));
        });
        bookmarkMenu_->addSeparator();
        if (pages.isEmpty()) bookmarkMenu_->addAction(QStringLiteral("저장한 책갈피 없음"))->setEnabled(false);
        for (int page : pages) {
            auto* jump = bookmarkMenu_->addAction(QStringLiteral("%1쪽").arg(page));
            jump->setObjectName(QStringLiteral("LunaBookmarkPage%1").arg(page));
            connect(jump, &QAction::triggered, this, [this, key, page] {
                if (bookmarkKey() == key)
                    editor_->getProgramController()->getPdfWidget()->getDrawWidgetProxy()->goToPage(page - 1);
            });
        }
    }
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == editor_.data() && event->type() == QEvent::EnabledChange) bar_->setEnabled(editor_->isEnabled());
        return QObject::eventFilter(watched, event);
    }
    void synchronize() {
        if (!editor_ || !editor_->getProgramController()) return;
        bar_->setEnabled(editor_->isEnabled());
        copyButton_->setEnabled(bool(editor_->getProgramController()->getDocument()));
        bookmarkButton_->setEnabled(copyButton_->isEnabled());
        auto* nativePage = editor_->findChild<QSpinBox*>(QStringLiteral("pageNumberSpinBox"));
        auto* nativeCount = editor_->findChild<QLabel*>(QStringLiteral("pageNumberLabel"));
        auto* nativeZoom = editor_->findChild<QDoubleSpinBox*>(QStringLiteral("pageZoomSpinBox"));
        if (!nativePage || !nativeCount || !nativeZoom) return;
        const bool unsaved=editor_->getProgramController()->getDocument() &&
            editor_->getProgramController()->hasUnsavedChanges();
        saveStatus_->setText(unsaved?QStringLiteral("●"):QString());
        saveStatus_->setToolTip(unsaved?QStringLiteral("저장하지 않은 PDF 변경 사항이 있습니다"):
            QStringLiteral("PDF 변경 사항 없음"));
        page_->setEnabled(nativePage->isEnabled()); zoom_->setEnabled(nativePage->isEnabled());
        {
            const QSignalBlocker block(page_);
            const bool hasDocument = bool(editor_->getProgramController()->getDocument());
            const int minimum = hasDocument ? nativePage->minimum() : 0;
            const int maximum = hasDocument ? nativePage->maximum() : 0;
            if (page_->minimum() != minimum || page_->maximum() != maximum) page_->setRange(minimum, maximum);
            const QString suffix = nativeCount->text().isEmpty() ? QStringLiteral(" / 0") : nativeCount->text();
            // setSuffix refreshes the line editor even for unchanged text.
            // Polling must preserve a focused user's selection and pending input.
            if (page_->suffix() != suffix) page_->setSuffix(suffix);
            // A new window can initially focus this control before loading
            // completes. Update its valid range/count even then, without
            // overwriting a user's in-progress page value on later ticks.
            if (!page_->hasFocus()) page_->setValue(hasDocument ? nativePage->value() : 0);
        }
        if (!zoom_->hasFocus() && !zoom_->lineEdit()->hasFocus()) {
            const QSignalBlocker block(zoom_); const double value = nativeZoom->value();
            zoom_->setCurrentText(QString::number(value, 'f', qFuzzyIsNull(value - qRound(value)) ? 0 : 1) + QLatin1Char('%'));
        }
    }
    QMainWindow& shell_;
    QToolBar* bar_ = nullptr;
    QPointer<pdfviewer::PDFEditorMainWindow> editor_;
    bool zoomTextDirty_ = false;
    QSpinBox* page_ = nullptr;
    QComboBox* zoom_ = nullptr;
    QWidgetAction *pageAction_ = nullptr, *zoomAction_ = nullptr;
    QAction* separators_[5]{};
    QMenu* markerMenu_ = nullptr;
    QList<QAction*> markerChecks_;
    QAction* customMarkerCheck_ = nullptr;
    QToolButton* markerButton_ = nullptr;
    QWidgetAction* markerButtonAction_ = nullptr;
    QWidget* spacer_ = nullptr;
    QWidgetAction* spacerAction_ = nullptr;
    QWidget* rightGroup_ = nullptr;
    QWidgetAction* rightGroupAction_ = nullptr;
    QToolButton *copyButton_ = nullptr, *searchButton_ = nullptr, *printButton_ = nullptr;
    QToolButton* bookmarkButton_ = nullptr;
    QMenu* bookmarkMenu_ = nullptr;
    QLabel* saveStatus_ = nullptr;
    QWidgetAction* saveStatusAction_ = nullptr;
    QTimer poll_;
};
}

QIcon readerIcon(const QString& name) { return QIcon(new ReaderIcon(name)); }

void bindCommonReaderToolbar(QMainWindow& shell, pdfviewer::PDFEditorMainWindow& editor) {
    auto* adapter = dynamic_cast<CommonReaderToolbar*>(shell.findChild<QObject*>(QStringLiteral("LunaCommonReaderAdapter")));
    if (!adapter) adapter = new CommonReaderToolbar(shell);
    adapter->bind(editor);
}
void unbindCommonReaderToolbar(QMainWindow& shell) {
    if (auto* adapter = dynamic_cast<CommonReaderToolbar*>(shell.findChild<QObject*>(QStringLiteral("LunaCommonReaderAdapter")))) adapter->unbind();
}

void hideAdvancedToolbars(pdfviewer::PDFEditorMainWindow& window) {
    for (auto* toolbar : window.findChildren<QToolBar*>()) {
        if (toolbar->objectName() != QStringLiteral("mainToolBar") && toolbar->objectName() != QStringLiteral("LunaLibraryToolbar") && window.toolBarArea(toolbar) != Qt::NoToolBarArea) toolbar->hide();
    }
    if (auto* commandSearch = window.menuBar()->cornerWidget(Qt::TopRightCorner)) commandSearch->hide();
}

void installReaderToolbar(pdfviewer::PDFEditorMainWindow& window, QToolBar& bar, QAction& libraryToggle) {
    const auto original = bar.actions();
    QList<QAction*> widgets;
    for (auto* action : original) {
        if (auto* widgetAction = qobject_cast<QWidgetAction*>(action)) {
            if (auto* widget = widgetAction->defaultWidget())
                if (widget->objectName() == QStringLiteral("pageNumberSpinBox") || widget->objectName() == QStringLiteral("pageNumberLabel") || widget->objectName() == QStringLiteral("pageZoomSpinBox")) widgets.append(action);
        }
        bar.removeAction(action); // Retain the QAction and default-widget ownership.
    }
    auto* advanced = window.findChild<QMenu*>(QStringLiteral("menuTools"));
    for (auto* toolbar : window.findChildren<QToolBar*>()) {
        if (toolbar->objectName() == QStringLiteral("LunaLibraryToolbar")) continue;
        if (toolbar != &bar && window.toolBarArea(toolbar) == Qt::NoToolBarArea) continue;
        const auto actions = toolbar == &bar ? original : toolbar->actions();
        for (auto* action : actions)
            if (!action->isSeparator() && !qobject_cast<QWidgetAction*>(action) && !inMenu(window, action) && advanced) advanced->addAction(action);
    }
    auto add = [&](const char* name, const char* icon, const QString& text, const QString& tooltip) {
        if (auto* action = nativeAction(window, name)) {
            action->setIcon(QIcon(new ReaderIcon(QString::fromLatin1(icon))));
            action->setText(text); action->setToolTip(tooltip); bar.addAction(action);
        }
    };
    libraryToggle.setIcon(QIcon(new ReaderIcon(QStringLiteral("panel"))));
    libraryToggle.setToolTip(QStringLiteral("왼쪽 라이브러리 접기 / 펼치기"));
    bar.addAction(&libraryToggle);
    add("actionOpen", "open", QStringLiteral("PDF 열기"), QStringLiteral("PDF 열기 (Ctrl+O)"));
    add("actionSave", "save", QStringLiteral("현재 PDF 저장"), QStringLiteral("현재 열린 PDF 저장 (Ctrl+S). 원본 보존은 파일 → 다른 이름으로 저장."));
    bar.addSeparator();
    add("actionGoToPreviousPage", "previous", QStringLiteral("이전 페이지"), QStringLiteral("이전 페이지"));
    for (auto* action : widgets) if (qobject_cast<QWidgetAction*>(action)->defaultWidget()->objectName() != QStringLiteral("pageZoomSpinBox")) bar.addAction(action);
    add("actionGoToNextPage", "next", QStringLiteral("다음 페이지"), QStringLiteral("다음 페이지"));
    add("actionZoom_Out", "minus", QStringLiteral("축소"), QStringLiteral("PDF 축소"));
    add("actionZoom_In", "plus", QStringLiteral("확대"), QStringLiteral("PDF 확대"));
    for (auto* action : widgets) if (qobject_cast<QWidgetAction*>(action)->defaultWidget()->objectName() == QStringLiteral("pageZoomSpinBox")) bar.addAction(action);
    bar.addSeparator();
    add("actionSelectText", "select", QStringLiteral("텍스트 선택"), QStringLiteral("텍스트 드래그 선택 / 복사 (Ctrl+C)"));
    // New reading actions are installed by ReadingInteraction below. Native
    // highlight/sticky-note actions remain reachable from Insert menus.
    // Native click-to-delete is kept in Tools, not in the compact toolbar.
    if (auto* nativeDelete = nativeAction(window, "actionDeleteAnnotation"))
        nativeDelete->setToolTip(QStringLiteral("기타 주석을 직접 클릭해 삭제합니다. 형광펜은 선택형 지우개를 사용하세요."));
    bar.addSeparator();
    add("LunaCropThumbnail", "crop", QStringLiteral("논문 목록 썸네일 크롭"), QStringLiteral("PDF 화면에서 영역을 선택해 논문 목록 썸네일 PNG로 저장"));
    add("actionFind", "search", QStringLiteral("본문 검색"), QStringLiteral("PDF 본문 검색 (Ctrl+F)"));
    add("actionPrint", "print", QStringLiteral("인쇄"), QStringLiteral("PDF 인쇄 (Ctrl+P)"));
    bar.setMovable(false); bar.setFloatable(false); bar.setOrientation(Qt::Horizontal);
    bar.setToolButtonStyle(Qt::ToolButtonIconOnly); bar.setIconSize(QSize(20,20));
    bar.setFont(QFont(QStringLiteral("Segoe UI"), 10));
    bar.setFixedHeight(qMax(42, QFontMetrics(bar.font()).height() + 16));
    if (auto* more = bar.findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")))
        more->setToolTip(QStringLiteral("도구 더 보기 (라이브러리를 접으면 모든 도구가 표시됩니다)"));
    if (auto* page = window.findChild<QSpinBox*>(QStringLiteral("pageNumberSpinBox"))) {
        page->setFixedWidth(48); page->setToolTip(QStringLiteral("현재 페이지 (숫자 입력 후 Enter)"));
    }
    if (auto* count = window.findChild<QLabel*>(QStringLiteral("pageNumberLabel"))) count->setToolTip(QStringLiteral("전체 페이지 수"));
    if (auto* zoom = window.findChild<QDoubleSpinBox*>(QStringLiteral("pageZoomSpinBox"))) {
        zoom->setFixedWidth(80); zoom->setToolTip(QStringLiteral("확대 비율 (백분율 입력 후 Enter)"));
    }
    if (auto* saveAs = nativeAction(window, "actionSave_As")) {
        saveAs->setText(QStringLiteral("다른 이름으로 저장…"));
        saveAs->setToolTip(QStringLiteral("원본을 보존하는 PDF 복사본 저장 (Ctrl+Shift+S)"));
    }
    // PDF4QT already has a native document-properties Fonts tab that scans
    // page font resources asynchronously. Expose it directly rather than
    // duplicating font parsing or exporting potentially licensed font data.
    // Every native editor owns its own action; the shell rebinds that editor's
    // File menu on tab change, so a previous tab can never be inspected.
    if (auto* properties = nativeAction(window, "actionProperties")) {
        if (auto* fileMenu = window.findChild<QMenu*>(QStringLiteral("menuFile"))) {
            auto* inventory = new QAction(QStringLiteral("PDF 글꼴 정보…"), &window);
            inventory->setObjectName(QStringLiteral("LunaDocumentFontInventory"));
            inventory->setToolTip(QStringLiteral("현재 PDF의 사용 글꼴·유형·인코딩·포함 여부 확인"));
            inventory->setEnabled(properties->isEnabled());
            QObject::connect(properties, &QAction::changed, inventory,
                [inventory, properties] { inventory->setEnabled(properties->isEnabled()); });
            QObject::connect(inventory, &QAction::triggered, &window,
                [editor = QPointer<pdfviewer::PDFEditorMainWindow>(&window), properties] {
                    if (!editor || !properties->isEnabled() || !editor->getProgramController() ||
                        !editor->getProgramController()->getDocument()) return;
                    // The existing action enters QDialog::exec(). Queue a
                    // selection for its modal event loop, then let PDF4QT
                    // own the dialog, document lifetime and async font scan.
                    QTimer::singleShot(0, editor, [editor] {
                        if (!editor) return;
                        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                        if (!dialog || dialog->objectName() != QStringLiteral("PDFDocumentPropertiesDialog") ||
                            dialog->parentWidget() != editor) return;
                        auto* tabs = dialog->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
                        auto* fonts = dialog->findChild<QWidget*>(QStringLiteral("fontsTab"));
                        if (!tabs || !fonts || tabs->indexOf(fonts) < 0) return;
                        tabs->setCurrentWidget(fonts);
                        tabs->setTabText(tabs->indexOf(fonts), QStringLiteral("글꼴"));
                        if (auto* group = dialog->findChild<QGroupBox*>(QStringLiteral("fontsGroupBox")))
                            group->setTitle(QStringLiteral("이 문서에 사용된 글꼴"));
                        dialog->setWindowTitle(QStringLiteral("PDF 글꼴 정보"));
                        if (auto* tree = fonts->findChild<QTreeWidget*>(QStringLiteral("fontsTreeWidget"))) {
                            auto* copy = new QAction(QStringLiteral("글꼴 정보 복사"), tree);
                            copy->setObjectName(QStringLiteral("LunaCopyFontInformation"));
                            copy->setShortcut(QKeySequence::Copy);
                            copy->setShortcutContext(Qt::WidgetShortcut);
                            copy->setEnabled(tree->currentItem());
                            tree->addAction(copy);
                            tree->setContextMenuPolicy(Qt::ActionsContextMenu);
                            QObject::connect(tree, &QTreeWidget::currentItemChanged, copy,
                                [copy](QTreeWidgetItem* current) { copy->setEnabled(current); });
                            QObject::connect(copy, &QAction::triggered, tree, [tree] {
                                auto* item = tree->currentItem();
                                if (!item) return;
                                while (item->parent()) item = item->parent();
                                QStringList lines;
                                auto append = [&](auto&& self, const QTreeWidgetItem* row, int depth) -> void {
                                    if (!row->text(0).isEmpty()) {
                                        QString line = QString(depth * 2, QLatin1Char(' ')) + row->text(0);
                                        if (!row->text(1).isEmpty()) line += QStringLiteral("\t") + row->text(1);
                                        lines.append(line);
                                    }
                                    for (int i = 0; i < row->childCount(); ++i)
                                        self(self, row->child(i), depth + 1);
                                };
                                append(append, item, 0);
                                QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
                            });
                        }
                    });
                    properties->trigger();
                });
            fileMenu->insertAction(properties, inventory);
        }
    }
    hideAdvancedToolbars(window);
    auto* interaction = new ReadingInteraction(window);
    // The actions are created after the adapter to preserve QObject ownership;
    // both the embedded toolbar and the shell's common toolbar bind by name.
    if (auto* note = window.findChild<QAction*>(QStringLiteral("LunaFreeTextBox")))
        bar.insertAction(nativeAction(window, "actionFind"), note);
    bar.addSeparator();
    if (auto* erase = window.findChild<QAction*>(QStringLiteral("LunaEraseSelected"))) bar.addAction(erase);
    for (int i = 1; i <= 8; ++i) {
        if (auto* swatch = window.findChild<QAction*>(QStringLiteral("LunaHighlightSwatch%1").arg(i)))
            bar.addAction(swatch);
    }
    Q_UNUSED(interaction);
}

bool verifyReaderToolbar(pdfviewer::PDFEditorMainWindow& window, QString& error, bool geometry) {
    auto fail = [&](const char* message) { error = QString::fromLatin1(message); return false; };
    auto* bar = window.findChild<QToolBar*>(QStringLiteral("mainToolBar"));
    if (!bar || !bar->isVisible() || bar->orientation() != Qt::Horizontal) return fail("Reading toolbar missing");
    const QStringList allowed = {"LunaCropThumbnail", "LunaOpenDocuments", "actionSave", "actionGoToPreviousPage", "actionGoToNextPage", "actionZoom_Out", "actionZoom_In", "actionSelectText", "LunaFreeTextBox", "LunaEraseSelected", "actionFind", "actionPrint", "LunaHighlightSwatch1", "LunaHighlightSwatch2", "LunaHighlightSwatch3", "LunaHighlightSwatch4", "LunaHighlightSwatch5", "LunaHighlightSwatch6", "LunaHighlightSwatch7", "LunaHighlightSwatch8"};
    int controls = 0;
    for (auto* action : bar->actions()) {
        if (action->isSeparator()) continue;
        if (auto* wa = qobject_cast<QWidgetAction*>(action)) {
            auto* widget = wa->defaultWidget();
            if (!widget || !QStringList{"pageNumberSpinBox","pageNumberLabel","pageZoomSpinBox"}.contains(widget->objectName())) return fail("Unexpected reading toolbar widget");
            ++controls; continue;
        }
        if (!allowed.contains(action->objectName()) || action->toolTip().isEmpty()) return fail("Unexpected reading toolbar action or missing tooltip");
    }
    if (controls != 3) return fail("Native page/zoom widget actions lost");
    for (const auto& name : allowed) if (!bar->actions().contains(window.findChild<QAction*>(name))) return fail("Essential reading action missing");
    const auto toolbarOrder = bar->actions();
    const int printIndex = toolbarOrder.indexOf(nativeAction(window, "actionPrint"));
    if (printIndex < 0 || printIndex + 10 >= toolbarOrder.size() ||
        !toolbarOrder[printIndex + 1]->isSeparator() ||
        toolbarOrder[printIndex + 2] != nativeAction(window, "LunaEraseSelected") ||
        toolbarOrder[printIndex + 3] != window.findChild<QAction*>(QStringLiteral("LunaHighlightSwatch1")))
        return fail("Print / eraser / colored marker order regressed");
    for (int i = 1; i <= 8; ++i)
        if (toolbarOrder[printIndex + 2 + i] !=
            window.findChild<QAction*>(QStringLiteral("LunaHighlightSwatch%1").arg(i)))
            return fail("Inline highlight palette order regressed");
    for (auto* other : window.findChildren<QToolBar*>())
        if (other != bar && other->objectName() != QStringLiteral("LunaLibraryToolbar") && window.toolBarArea(other) != Qt::NoToolBarArea && other->isVisible()) return fail("Advanced toolbar unexpectedly visible");
    for (const char* name : {"actionSave_As","actionPageLayoutContinuous","actionPageLayoutSinglePage","actionPageLayoutTwoPages","actionCreateTextUnderline","actionBookmarkPage"})
        if (!inMenu(window, nativeAction(window, name))) return fail("Native advanced action no longer reachable in menus");
    if (geometry) {
        if (bar->height() < 40 || bar->height() > qMax(44, QFontMetrics(bar->font()).height() + 16)) return fail("Reading toolbar is not one compact row");
        QList<QRect> occupied;
        for (auto* action : bar->actions()) {
            if (action->isSeparator()) continue;
            auto* widget = bar->widgetForAction(action);
            if (!widget || !widget->isVisible()) continue; // Qt overflow menu keeps narrow windows usable.
            const QRect rect = widget->geometry();
            if (!bar->rect().contains(rect)) return fail("Visible toolbar control is clipped");
            for (const auto& previous : occupied) if (previous.intersects(rect)) return fail("Toolbar controls overlap");
            occupied.append(rect);
        }
        // Folding keeps the restore tabs in each original splitter slot.
        // Neither control moves into PDF toolbar space or a floating overlay.
        auto* navigationToggle = window.findChild<QToolButton*>(QStringLiteral("LunaNavigationCollapseButton"));
        auto* documentsToggle = window.findChild<QToolButton*>(QStringLiteral("LunaDocumentsCollapseButton"));
        auto* navFold = window.findChild<QWidget*>(QStringLiteral("LunaNavigationFold"));
        auto* docsFold = window.findChild<QWidget*>(QStringLiteral("LunaDocumentsFold"));
        auto* navRestore = window.findChild<QToolButton*>(QStringLiteral("LunaNavigationRestoreButton"));
        auto* docsRestore = window.findChild<QToolButton*>(QStringLiteral("LunaDocumentsRestoreButton"));
        if (!navigationToggle || !documentsToggle || !navFold || !docsFold ||
            !navRestore || !docsRestore ||
            navRestore->parentWidget() != navFold || docsRestore->parentWidget() != docsFold ||
            navigationToggle->icon().isNull() || documentsToggle->icon().isNull())
            return fail("Independent pane-heading collapse buttons missing");
        for (const auto& expected : QList<QPair<QToolButton*, QString>>{
                 {navigationToggle, QStringLiteral("LunaLibraryHeader")},
                 {documentsToggle, QStringLiteral("LunaPaperHeader")}}) {
            auto* header = expected.first->parentWidget();
            if (!header || header->objectName() != expected.second ||
                !header->rect().contains(expected.first->geometry()))
                return fail("Panel heading control is clipped or detached");
        }
        if (navFold->isVisible() || docsFold->isVisible() ||
            navRestore->isVisible() || docsRestore->isVisible())
            return fail("Inline restore tab visible while both panels are expanded");
        if (auto* more = bar->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")))
            if (more->isVisible()) for (const auto& rect : occupied)
                if (more->geometry().intersects(rect)) return fail("Toolbar overflow button overlaps a control");
        // At a narrow effective desktop, Qt's overflow stays on one row. The
        // always-visible panel toggle must reveal every essential control.
        if (bar->width() < 700) {
            auto* focus = window.findChild<QAction*>(QStringLiteral("LunaFocusMode"));
            const bool change = !focus->isChecked();
            if (change) { focus->trigger(); QCoreApplication::processEvents(); }
            bool allVisible = true;
            for (auto* action : bar->actions()) if (!action->isSeparator()) {
                auto* control = bar->widgetForAction(action);
                if (!control || !control->isVisible()) allVisible = false;
            }
            if (change) { focus->trigger(); QCoreApplication::processEvents(); }
            if (!allVisible) return fail("Essential tools remain hidden after collapsing library");
        }
    }
    return true;
}
}
