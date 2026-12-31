"""Instrument the pinned engine without moving GUI work across threads."""
import sys
from pathlib import Path


def verify_pinned_text_layout(normalized: bytes) -> str:
    """Accept exact pinned PDF4QT OR its independently SHA-verified script patch.

    The script correction is applied earlier in the Windows workflow. Reversing
    exactly its three known edits must reproduce the pinned upstream blob.
    Unrecognized source changes always fail closed.
    """
    import hashlib
    # Both supported invocations must resolve the same pinned patch module:
    #   python tools/apply_performance.py ...  (script: sys.path[0] == tools/)
    #   from tools.apply_performance import ...  (package: repo on sys.path)
    if __package__:
        from .patch_script_text_layout import (
            PINNED_BLOB_SHA1, INTRO, HELPER, BEFORE_LINE, AFTER_LINE,
            BEFORE_SCRIPT_SETUP, AFTER_SCRIPT_SETUP, BEFORE_SCRIPT_ATTACH, AFTER_SCRIPT_ATTACH,
            BEFORE_ROW_FRAGMENTS, AFTER_ROW_FRAGMENTS,
            BEFORE_SPACE, AFTER_SPACE, MARKER, BEFORE_HORIZONTAL_BLOCK,
            AFTER_HORIZONTAL_BLOCK, BEFORE_HORIZONTAL_ORDER, AFTER_HORIZONTAL_ORDER,
            BEFORE_COLUMN_ORDER, AFTER_COLUMN_ORDER, BEFORE_READING_RANGE, AFTER_READING_RANGE, BEFORE_COPY_RANGE, AFTER_COPY_RANGE, SOURCE_ORDER_PATCHES,
        )
    else:
        from patch_script_text_layout import (
            PINNED_BLOB_SHA1, INTRO, HELPER, BEFORE_LINE, AFTER_LINE,
            BEFORE_SCRIPT_SETUP, AFTER_SCRIPT_SETUP, BEFORE_SCRIPT_ATTACH, AFTER_SCRIPT_ATTACH,
            BEFORE_ROW_FRAGMENTS, AFTER_ROW_FRAGMENTS,
            BEFORE_SPACE, AFTER_SPACE, MARKER, BEFORE_HORIZONTAL_BLOCK,
            AFTER_HORIZONTAL_BLOCK, BEFORE_HORIZONTAL_ORDER, AFTER_HORIZONTAL_ORDER,
            BEFORE_COLUMN_ORDER, AFTER_COLUMN_ORDER, BEFORE_READING_RANGE, AFTER_READING_RANGE, BEFORE_COPY_RANGE, AFTER_COPY_RANGE, SOURCE_ORDER_PATCHES,
        )

    def git_blob_sha(payload: bytes) -> str:
        return hashlib.sha1(
            b'blob ' + str(len(payload)).encode('ascii') + b'\0' + payload
        ).hexdigest()

    if b'\r' in normalized:
        raise ValueError('Unnormalized PDFTextLayout line endings')
    if git_blob_sha(normalized) == PINNED_BLOB_SHA1:
        return normalized.decode('utf-8')

    source = normalized.decode('utf-8')
    if source.count(MARKER) != 1:
        raise ValueError('Unrecognized pinned PDFTextLayout source; refuse selection display patch')
    patched_source = source
    for before, after in reversed(SOURCE_ORDER_PATCHES):
        if source.count(after) != 1:
            raise ValueError('Unexpected script-patched PDFTextLayout source-order modifications')
        source = source.replace(after, before, 1)
    for exact in (HELPER, AFTER_LINE, AFTER_SCRIPT_SETUP, AFTER_SCRIPT_ATTACH, AFTER_ROW_FRAGMENTS,
                  AFTER_SPACE, AFTER_HORIZONTAL_BLOCK, AFTER_HORIZONTAL_ORDER,
                  AFTER_COLUMN_ORDER, AFTER_READING_RANGE, AFTER_COPY_RANGE):
        if source.count(exact) != 1:
            raise ValueError('Unexpected script-patched PDFTextLayout modifications')
    upstream = source.replace(HELPER, '', 1).replace(AFTER_LINE, BEFORE_LINE, 1).replace(
        AFTER_SPACE, BEFORE_SPACE, 1
    ).replace(AFTER_HORIZONTAL_BLOCK, BEFORE_HORIZONTAL_BLOCK, 1).replace(
        AFTER_HORIZONTAL_ORDER, BEFORE_HORIZONTAL_ORDER, 1
    ).replace(AFTER_COLUMN_ORDER, BEFORE_COLUMN_ORDER, 1).replace(
        AFTER_READING_RANGE, BEFORE_READING_RANGE, 1
    ).replace(
        AFTER_COPY_RANGE, BEFORE_COPY_RANGE, 1
    )
    upstream = upstream.replace(AFTER_SCRIPT_SETUP, BEFORE_SCRIPT_SETUP, 1).replace(
        AFTER_SCRIPT_ATTACH, BEFORE_SCRIPT_ATTACH, 1
    ).replace(AFTER_ROW_FRAGMENTS, BEFORE_ROW_FRAGMENTS, 1)
    if upstream.count(INTRO) != 1 or git_blob_sha(upstream.encode('utf-8')) != PINNED_BLOB_SHA1:
        raise ValueError('Script-patched PDFTextLayout does not reverse to pinned upstream')
    return patched_source


def patch_highlight_hover(root):
    import hashlib
    path = root / 'Pdf4QtLibWidgets/sources/pdfwidgetannotation.cpp'
    raw = path.read_bytes()
    payload = raw.replace(b'\r\n', b'\n')
    blob = b'blob ' + str(len(payload)).encode('ascii') + b'\0' + payload
    if hashlib.sha1(blob).hexdigest() != '14b34064d089e5d7642f3459607c2852b67bfd40':
        raise ValueError('Unknown PDF4QT annotation widget source')
    source = payload.decode('utf-8')
    changes = (
        ('''            QPainterPath path;
            path.addRect(annotationRect);
            path = matrix.map(path);

            if (path.contains(event->pos()))
            {
                pageAnnotation.appearance = hoverAppearance;''',
         '''            // Reject distant annotations before allocating a transformed path.
            // Keep the exact polygon hit for rotated pages and click/edit behavior.
            const bool hitsAnnotation = matrix.mapRect(annotationRect).contains(event->pos()) && [&] {
                QPainterPath path;
                path.addRect(annotationRect);
                return matrix.map(path).contains(event->pos());
            }();
            const bool quietHighlight = pageAnnotation.annotation->getType() == AnnotationType::Highlight;
            if (hitsAnnotation)
            {
                pageAnnotation.appearance = quietHighlight ? PDFAppeareanceStreams::Appearance::Normal : hoverAppearance;'''),
        ('''                // Generate tooltip
                if (m_tooltip.isEmpty())''',
         '''                // Highlights are visually passive; only explicit clicks expose notes.
                if (!quietHighlight && m_tooltip.isEmpty())'''),
        ('''            QPainterPath path;
            path.addRect(pageAnnotation.annotation->getRectangle());
            path = matrix.map(path);

            if (!path.contains(widgetPos))''',
         '''            const QRectF annotationRect = pageAnnotation.annotation->getRectangle();
            if (!matrix.mapRect(annotationRect).contains(widgetPos))
            {
                continue;
            }
            QPainterPath path;
            path.addRect(annotationRect);
            path = matrix.map(path);

            if (!path.contains(widgetPos))'''),
        ('''                m_hoveredAnnotation.pageIndex = pageIndex;
                m_hoveredAnnotation.annotation = pageAnnotation->annotation->getSelfReference();

                if (canTransformAnnotation''',
         '''                const bool quietHighlight = pageAnnotation->annotation->getType() == AnnotationType::Highlight;
                if (!quietHighlight)
                {
                    m_hoveredAnnotation.pageIndex = pageIndex;
                    m_hoveredAnnotation.annotation = pageAnnotation->annotation->getSelfReference();
                }

                if (canTransformAnnotation'''),
    )
    for old, new in changes:
        if source.count(old) != 1:
            raise ValueError('Non-unique annotation hover anchor')
        source = source.replace(old, new, 1)
    newline = b'\r\n' if b'\r\n' in raw else b'\n'
    path.write_bytes(source.encode('utf-8').replace(b'\n', newline))


def apply(root):
    patch_highlight_hover(root)
    header = (Path(__file__).resolve().parents[1] / 'src/lunaperformance.h').read_bytes()
    def patch(relative, replacements):
        path = root / relative
        source = path.read_text(encoding='utf-8')
        for old, new in replacements:
            if source.count(old) != 1:
                raise ValueError(f'Non-unique performance anchor: {relative}: {old[:80]}')
            source = source.replace(old, new, 1)
        path.write_text('#include "lunaperformance.h"\n' + source, encoding='utf-8')
        (path.parent / 'lunaperformance.h').write_bytes(header)
    def span(signature, name):
        return (signature + '\n{', signature + '\n{\n    luna::PerformanceSpan lunaSpan("' + name + '");')
    patch('Pdf4QtLibGui/pdfprogramcontroller.h', [
        ('    struct AsyncReadingResult\n    {', '    struct AsyncReadingResult\n    {\n        qint64 lunaWorkerFinished = 0;'),
    ])
    patch('Pdf4QtLibGui/pdfprogramcontroller.cpp', [
        span('void PDFProgramController::openDocument(const QString& fileName)', 'controller-dispatch'),
        span('void PDFProgramController::onDocumentReadingFinished()', 'document-layout-and-install'),
        span('void PDFProgramController::readSettings(Settings settingsFlags)', 'controller-settings'),
        ('    auto readDocument = [this, fileName]() -> AsyncReadingResult',
         '    const auto queuedAt = luna::performanceNow();\n    auto readDocument = [this, fileName, queuedAt]() -> AsyncReadingResult'),
        ('        AsyncReadingResult result;', '        luna::performanceEvent("reader-worker-queue", queuedAt);\n        AsyncReadingResult result;'),
        ('        return result;\n    };\n    m_future = QtConcurrent::run(readDocument);',
         '        result.lunaWorkerFinished = luna::performanceNow();\n        return result;\n    };\n    m_future = QtConcurrent::run(readDocument);'),
        ('    AsyncReadingResult result = m_future.result();',
         '    AsyncReadingResult result = m_future.result();\n    luna::performanceEvent("worker-to-gui-delivery", result.lunaWorkerFinished);'),
        ('            result.signatures = pdf::PDFSignatureHandler::verifySignatures(form, reader.getSource(), parameters);',
         '            const auto signatureStart = luna::performanceNow();\n            result.signatures = pdf::PDFSignatureHandler::verifySignatures(form, reader.getSource(), parameters);\n            luna::performanceEvent("signature-verification", signatureStart);'),
        ('\n        pdf::PDFDocument document = reader.readFromFile(fileName);',
         '\n        const auto parseStart = luna::performanceNow();\n        pdf::PDFDocument document = reader.readFromFile(fileName);\n        luna::performanceEvent("pdf-parse", parseStart);'),
    ])
    patch('Pdf4QtLibCore/sources/pdfdocumentreader.cpp', [
        ('            return readFromBuffer(device->readAll());',
         '            const auto ioStart = luna::performanceNow();\n            const QByteArray bytes = device->readAll();\n            luna::performanceEvent("pdf-file-read", ioStart);\n            return readFromBuffer(bytes);'),
    ])
    patch('Pdf4QtLibGui/pdftexttospeech.cpp', [span('void PDFTextToSpeech::setSettings(const PDFViewerSettings* viewerSettings)', 'speech-engine-settings')])
    patch('Pdf4QtLibCore/sources/pdfcms.cpp', [span('PDFCMSSettings PDFCMSManager::getDefaultSettings() const', 'color-profile-defaults')])
    patch('Pdf4QtLibWidgets/sources/pdfdrawspacecontroller.cpp', [
        ('QColor backgroundColor = darkScheme ? QColor(34, 34, 34) : QColor(Qt::lightGray);',
         'QColor backgroundColor = darkScheme ? QColor(34, 34, 34) : QColor("#DFE5ED");'),
    ])
    patch('Pdf4QtLibWidgets/sources/pdfdrawwidget.cpp', [
        ('void PDFDrawWidget::resizeEvent(QResizeEvent* event)', 'void PDFDrawWidget::resizeEvent(QResizeEvent* event)'),
        ('\n}\n\nvoid PDFDrawWidget::resizeEvent', '''
    if (property("LunaOpenStart").isValid() && isVisible()) {
        auto* proxy = getPDFWidget()->getDrawWidgetProxy();
        for (auto page : proxy->getPagesIntersectingRect(rect())) {
            if (proxy->getCompiler()->getCompiledPage(page, PDFAsynchronousPageCompiler::CompileMode::None)) {
                luna::performanceEvent("request-to-first-page-paint", property("LunaOpenStart").toLongLong());
                setProperty("LunaOpenStart", QVariant());
                break;
            }
        }
    }
}

void PDFDrawWidget::resizeEvent'''),
    ])

    # The pinned PDF4QT text selector draws each independent PDF text run as
    # a separate blue rectangle. Scientific PDFs split one *visual* sentence
    # into many runs, exposing gaps even where the drag selected every word.
    # Paint adjoining runs as one contiguous on-screen band. Text extraction,
    # selection endpoints and stored annotations remain unchanged.
    import hashlib
    selection_path = root / 'Pdf4QtLibCore/sources/pdftextlayout.cpp'
    raw = selection_path.read_bytes()
    normalized = raw.replace(b'\r\n', b'\n')
    source = verify_pinned_text_layout(normalized)
    # PDF4QT's rectangle selection considers every rotated block separately.
    # On journal proofs, a diagonal ARTICLE IN PRESS watermark intersects
    # horizontal paragraphs and is unintentionally selected/copied as text.
    # Prefer horizontal text only WHEN the drag also hits a horizontal block;
    # keep legitimate rotated-only selections available.
    selector_anchor = '    size_t blockId = 0;\\n    for (PDFTextBlock& block : m_blocks)\\n    {'
    selector_anchor = selector_anchor.replace('\\n', '\n')
    if source.count(selector_anchor) != 1:
        raise ValueError('Native PDFTextLayout::createTextSelection anchor mismatch')
    select_start = source.index('PDFTextLayout::createTextSelection(')
    select_end = source.index('PDFTextLayout::selectBlock(', select_start)
    selector = source[select_start:select_end]
    if selector.count(selector_anchor) != 1 or selector.count('        QTransform angleMatrix;') != 1:
        raise ValueError('Native PDF selection block traversal changed')
    selector = selector.replace(selector_anchor, '''    const QRectF dragRegion = QRectF(point1, point2).normalized()
        .adjusted(-0.75, -0.75, 0.75, 0.75);
    bool dragIntersectsHorizontalText = false;
    for (const PDFTextBlock& candidate : m_blocks)
    {
        if (qAbs(candidate.getAngle()) <= 2.0 &&
            candidate.getBoundingBox().boundingRect().intersects(dragRegion))
        {
            dragIntersectsHorizontalText = true;
            break;
        }
    }
    size_t blockId = 0;
    for (PDFTextBlock& block : m_blocks)
    {
        // Keep the block index stable: selection pointers use layout block IDs.
        // Ignore rotated watermark text ONLY for a drag containing real
        // horizontal text. Rotated-only selection remains supported.
        if (dragIntersectsHorizontalText && qAbs(block.getAngle()) > 2.0)
        {
            ++blockId;
            continue;
        }''', 1)
    source = source[:select_start] + selector + source[select_end:]
    if source.count('#include <limits>') != 1:
        raise ValueError('PDFTextLayout standard-header anchor mismatch')
    source = source.replace('#include <limits>', '#include <algorithm>\n#include <limits>', 1)
    begin = source.index('void PDFTextSelectionPainter::draw(')
    finish = source.index('QPainterPath PDFTextSelectionPainter::prepareGeometry(', begin)
    old = source[begin:finish]
    if old.count('painter->drawPath(path);') != 1 or old.count('block.getCharacterRangeBoundingPath') != 1:
        raise ValueError('PDFTextSelectionPainter draw anchor mismatch')
    painted = r'''void PDFTextSelectionPainter::draw(QPainter* painter,
                                   PDFInteger pageIndex,
                                   PDFTextLayoutGetter& textLayoutGetter,
                                   const QTransform& matrix,
                                   const PDFColorConvertor& convertor)
{
    Q_ASSERT(painter);
    auto it = m_selection->begin(pageIndex);
    const auto itEnd = m_selection->end(pageIndex);
    if (it == itEnd) return;
    painter->save();

    struct LunaSelectionBand { QRectF rect; QColor color; };
    QList<LunaSelectionBand> fragments;
    const PDFTextLayout& layout = textLayoutGetter;
    const PDFTextBlocks& blocks = layout.getTextBlocks();
    for (; it != itEnd; ++it)
    {
        const PDFTextSelectionColoredItem& item = *it;
        const PDFCharacterPointer& start = item.start;
        const PDFCharacterPointer& end = item.end;
        if (start.blockIndex >= blocks.size() || start.pageIndex != end.pageIndex ||
            start.blockIndex != end.blockIndex) continue;
        const PDFTextBlock& block = blocks[start.blockIndex];
        QPainterPath path =
            block.getCharacterRangeBoundingPath(start, end, matrix, HEIGHT_INCREASE_FACTOR);
        // Adjacent line boxes can overlap with raised/lowered glyphs.
        // The default odd-even fill cuts transparent holes in the overlap.
        // Keep native geometry, but paint its union without segment outlines.
        path.setFillRule(Qt::WindingFill);
        QColor brush = item.color;
        brush.setAlphaF(SELECTION_ALPHA);
        painter->setPen(Qt::NoPen);
        painter->setBrush(convertor.convert(QBrush(brush, Qt::SolidPattern)));
        painter->drawPath(path);
        // Only the tiny gaps between horizontal runs may be bridged.
        if (qAbs(block.getAngle()) > 0.5 || qAbs(matrix.m12()) > 0.001 ||
            qAbs(matrix.m21()) > 0.001) continue;
        for (const QPolygonF& polygon : path.toSubpathPolygons())
        {
            const QRectF rect = polygon.boundingRect().normalized();
            if (rect.isValid() && rect.width() > 0.25 && rect.height() > 0.25)
                fragments.append({rect, item.color});
        }
    }
    std::sort(fragments.begin(), fragments.end(), [](const LunaSelectionBand& a, const LunaSelectionBand& b) {
        if (a.color.rgba() != b.color.rgba()) return a.color.rgba() < b.color.rgba();
        if (a.rect.center().y() != b.rect.center().y())
            return a.rect.center().y() < b.rect.center().y();
        return a.rect.left() < b.rect.left();
    });
    QList<LunaSelectionBand> bands;
    QList<LunaSelectionBand> gapBridges;
    // Express the cap in PDF points so zoom does not turn a narrow column
    // gutter into a bridge. Drawn word spaces in a single native line are
    // already covered by getCharacterRangeBoundingPath.
    const qreal gapLimit = 4.0 * qAbs(matrix.m11());
    for (const auto& fragment : fragments)
    {
        bool joined = false;
        for (auto& previous : bands)
        {
            const qreal h = qMin(previous.rect.height(), fragment.rect.height());
            const qreal gap = qMax(0.0, qMax(previous.rect.left(), fragment.rect.left()) -
                qMin(previous.rect.right(), fragment.rect.right()));
            // Bridge ordinary inter-word gaps, never the much larger gutter
            // between two PDF columns or neighboring text rows.
            if (previous.color == fragment.color &&
                qAbs(previous.rect.center().y() - fragment.rect.center().y()) <= h * 0.28 &&
                qAbs(previous.rect.height() - fragment.rect.height()) <= h * 0.4 &&
                gap <= qMin(gapLimit, 0.55 * h))
            {
                // Fill the missing inter-word strip ONLY. Do not repaint
                // the entire union rectangle over glyphs, whitespace,
                // footers, figures or unrelated embedded PDF text.
                const qreal y1 = qMax(previous.rect.top(), fragment.rect.top());
                const qreal y2 = qMin(previous.rect.bottom(), fragment.rect.bottom());
                if (gap > 0.25 && y2 > y1 + 0.25) {
                    const qreal x1 = qMin(previous.rect.right(), fragment.rect.right());
                    const qreal x2 = qMax(previous.rect.left(), fragment.rect.left());
                    if (x2 > x1) gapBridges.append({QRectF(QPointF(x1, y1), QPointF(x2, y2)), fragment.color});
                }
                previous.rect = previous.rect.united(fragment.rect);
                joined = true;
                break;
            }
        }
        if (!joined) bands.append(fragment);
    }
    painter->setPen(Qt::NoPen);
    for (const auto& bridge : gapBridges)
    {
        QColor brush = bridge.color;
        brush.setAlphaF(SELECTION_ALPHA);
        painter->setBrush(convertor.convert(QBrush(brush, Qt::SolidPattern)));
        painter->drawRect(bridge.rect);
    }
    painter->restore();
}

'''
    selection_path.write_bytes(source[:begin].encode('utf-8') +
        painted.encode('utf-8') + source[finish:].encode('utf-8'))


if __name__ == '__main__':
    apply(Path(sys.argv[1]))
