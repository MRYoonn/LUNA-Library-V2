"""Source contract checks only; none claim Windows runtime acceptance."""
from pathlib import Path
import ast
import unittest
from tools.smoke_windows import synthetic_pdf

ROOT = Path(__file__).resolve().parents[1]

class NativeTabsContract(unittest.TestCase):
    def test_synthetic_unique_words_preserve_xref(self):
        original = synthetic_pdf(2)
        for word in (b'alpha', b'bravo'):
            altered = original.replace(b'smoke', word)
            self.assertEqual(len(original), len(altered))
            self.assertIn(word, altered)
            self.assertEqual(original[original.index(b'xref\n'):], altered[altered.index(b'xref\n'):])

    def test_scripts_parse(self):
        for path in ('prepare.py', 'run_windows.py'):
            ast.parse((ROOT / 'experiments/native_tabs' / path).read_text(encoding='utf-8'))

    def test_workflow_remains_manual_and_proof_not_released(self):
        text = (ROOT / '.github/workflows/build-windows.yml').read_text(encoding='utf-8')
        self.assertIn('workflow_dispatch:', text)
        self.assertNotIn('  push:', text)
        self.assertNotIn('pull_request:', text)
        self.assertIn('native_tabs_proof:', text)
        self.assertIn("if: ${{ !inputs.native_tabs_proof && steps.engine-cache.outputs.cache-hit != 'true' }}", text)
        self.assertIn('Upload LUNA Windows portable artifact\n        if: ${{ !inputs.native_tabs_proof }}', text)

    def test_luna_standalone_identity_and_accessible_upstream_license(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        workflow = (ROOT / '.github/workflows/build-windows.yml').read_text(encoding='utf-8')
        notice = (ROOT / 'LICENSE_NOTICE.md').read_text(encoding='utf-8')
        guide = (ROOT / 'USER_GUIDE_KO.md').read_text(encoding='utf-8')
        # The UI must have its own brand, yet preserve all legally required
        # third-party attribution in the package and the accessible Help menu.
        for value in (
            'LunaAboutApp', 'LUNA Library 정보…',
            'LunaOpenSourceLicenses', '오픈소스 라이선스…',
            'help->removeAction(upstream)',
            'actionGetSource', 'actionBecomeASponsor', 'actionAbout',
            'LUNA_LICENSE_NOTICE.md', 'PDF4QT_LICENSE.txt',
        ):
            self.assertIn(value, tabs)
        self.assertIn('독립 실행형 Windows PDF 라이브러리', tabs)
        self.assertIn('QMessageBox dialog(QMessageBox::Information', tabs)
        self.assertIn('dialog.setDetailedText(', tabs)
        self.assertIn('Copy-Item \'pdf4qt/LICENSE\' "$output/PDF4QT_LICENSE.txt"', workflow)
        self.assertIn('Copy-Item \'LICENSE_NOTICE.md\' "$output/LUNA_LICENSE_NOTICE.md"', workflow)
        self.assertIn('Jakub Melka', notice)
        self.assertIn('별도의 PDF 뷰어', guide)
        self.assertNotIn('PDF4QT 페이지 미리보기 모델을 사용할 수 없습니다.', library)

    def test_integrated_panels_use_two_real_buttons_not_removed_combined_toggle(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        reader = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        # Build #205's native probe failed because the old single-button test
        # persisted after the UI had gained two independently collapsible panes.
        for source in (tabs, library, reader):
            self.assertNotIn('QStringLiteral("LunaCombinedPanelToggle")', source)
        for token in (
            'phase("ten real independent library/paper panel toggle cycles")',
            'QStringLiteral("LunaNavigationCollapseButton")',
            'QStringLiteral("LunaDocumentsCollapseButton")',
            'QStringLiteral("LunaNavigationRestoreButton")',
            'QStringLiteral("LunaDocumentsRestoreButton")',
            'QStringLiteral("LunaLibraryHeader")',
            'QStringLiteral("LunaPaperHeader")',
            'QStringLiteral("LunaNavigationFold")',
            'QStringLiteral("LunaDocumentsFold")',
            'integrationPanelClick(host, navigationToggle)',
            'integrationPanelClick(host, documentsToggle)',
            'integrationPanelClick(host, navRestore)',
            'integrationPanelClick(host, docsRestore)',
            'result["tenIndependentPanelToggleCycles"] = true;',
        ):
            self.assertIn(token, tabs, token)
        self.assertIn('for (int turn = 0; turn < 10; ++turn)', tabs)
        self.assertEqual(tabs.count('integrationPanelClick(host, navigationToggle)'), 1)
        self.assertEqual(tabs.count('integrationPanelClick(host, documentsToggle)'), 1)
        self.assertIn('panelButton(libraryHeading, folders,', library)
        self.assertIn('paperHeading->addWidget(paperCollapse, 0, Qt::AlignVCenter);', library)
        self.assertIn('!host.findChild<QWidget*>(QStringLiteral("LunaTabCorner"))', tabs)
        self.assertIn('PDF tab top rule or paper/PDF header vertical alignment regressed', tabs)
        self.assertIn('Folding library moved the button to the wrong side of papers', tabs)
        self.assertIn('Both folded slots were not adjacent at the window\'s left edge', tabs)
        self.assertIn('navSlot->width() == 36 && docsSlot->width() == 36', tabs)

    def test_build_206_native_memo_re_resolves_replaced_cards_and_checks_disk(self):
        # Build #206: QSettings and the screenshot contained the entered memo,
        # but a previously captured QListWidgetItem* failed the assertion.
        # Require a fresh, displayed card plus durable local persistence.
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('auto liveMemo = [&](const QString& expected)', tabs)
        start = tabs.index('auto liveMemo = [&](const QString& expected)')
        end = tabs.index('auto openContextMemo = [&]', start)
        section = tabs[start:end]
        for contract in (
            'integrationList(host, a->getProgramController()->getOriginalFileName(), &currentCard)',
            'paper = currentCard;',
            'QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256)',
            'saved.value(QStringLiteral("library/memos/") + key)',
            'currentCard->data(Qt::UserRole + 4).toString() == expected',
            'currentCard->toolTip().contains(expected)',
            'result["memoCommitDiagnostics"]',
            '"modelMatches", modelMatches',
            '"localSettingsMatch", diskMatches',
        ):
            self.assertIn(contract, section, contract)
        self.assertIn('integrationWait([&] { return liveMemo(QStringLiteral("초기 메모")); })', tabs)
        self.assertIn('integrationWait([&] { return liveMemo(memo); })', tabs)
        self.assertNotIn('return paper->data(Qt::UserRole + 4).toString() == QStringLiteral("초기 메모");', tabs)
        self.assertIn('const QPoint currentMemoLocation(liveCard.left() + 160,', tabs)
        self.assertIn('integrationClick(host, list->viewport(), currentMemoLocation, true)', tabs)

    def test_selection_first_highlight_and_freetext_contract(self):
        adapter = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        # pdfdrawspacecontroller.h only forward-declares the compiler.
        # pdfcompiler.h owns the complete type used by getTextLayoutLazy().
        self.assertIn('#include "pdfcompiler.h"', adapter)
        self.assertIn('page->getCropBox().normalized()', adapter)
        self.assertIn('rect.moveLeft(qBound(crop.left()', adapter)
        self.assertIn('rect.moveTop(qBound(crop.top()', adapter)
        for token in (
            'LunaHighlightSwatch%1', 'LunaEraseSelected', 'LunaFreeTextBox',
            'selected->getSelectedText().trimmed().isEmpty()',
            'PDFTextSelectionPainter painter(&selection)',
            'getHiglightArea().getQuadrilaterals()', 'createAnnotationHighlight(',
            'createAnnotationFreeText(', 'QRubberBand::Rectangle',
            'LunaFreeTextFont', 'LunaFreeTextSize',
            'textBox_->setChecked(false)', 'PDFDocumentModifier modifier',
            'isModificationAllowed()', 'c->getDocument() != originalDocument',
            'LunaFreeTextEditDialog', 'setAnnotationContents(annotationRef, nextText)',
            'LunaHighlightColor', 'annotations/highlightColor',
            'setFreeTextAnnotationStyle(annotationRef, style)',
        ):
            self.assertIn(token, adapter, token)
        for token in (
            'Reader phase: eight one-click highlight pens and recolor',
            'Selection-then-color did not write native highlight and return to SelectText',
            'Reader phase: recolor only selected overlap, preserve outer segments',
            'Partly overlapping recolor failed to retain old and new colors',
            'Recolor lost unselected old color or stacked alpha on new color',
            'Recolor Undo changed original saved highlight color or QuadPoints',
            'Expanded marker did not commit pink geometry beyond original green coverage',
            'Selection-first eraser did not preserve native undo',
            'Eraser click did not return to SelectText',
            'Selection-then-click eraser did not remove previous highlight',
            'Reader phase: eraser removes only chosen glyph range',
            'Eraser removed nonselected words from same highlight',
            'Partial eraser Undo did not restore original QuadPoints and color',
            'Reader phase: vertical middle-click autoscroll',
            'Escape did not cancel vertical autoscroll',
            'Reader phase: transparent on-page FreeText note',
            'LUNA default FreeText escaped PDF crop bounds',
            'FreeText note did not participate in native undo',
            'Reader phase: FreeText save and reopen',
            'persistedContentsFound',
            'LUNA FreeText save/reopen changed native annotation counts',
            'Reader phase: PowerPoint-style FreeText select and drag',
            'FreeText could not be dragged using text-selection mode',
            'Reader phase: PowerPoint-style FreeText resize handles',
            'FreeText corner handle did not resize the native PDF text box',
            'Reader phase: FreeText double-click edit',
            'LUNA FreeText double-click edit did not update the annotation',
            'visiblePageRect = visiblePage->rect.intersected(QRectF(widget->rect()))',
            'getPageUnderPoint(boxStart, &localBoxStart)',
            'getPageUnderPoint(boxEnd, &localBoxEnd)',
            'LUNA FreeText edit target offscreen: actual=',
        ):
            self.assertIn(token, smoke, token)
        self.assertNotIn('new QAction(readerIcon(QStringLiteral("highlight"))', adapter)
        self.assertNotIn('add("LunaHighlightSelected")', adapter)
        self.assertIn('add("LunaFreeTextBox")', adapter)
        self.assertIn('add("LunaEraseSelected")', adapter)
        self.assertIn('for (int i = 1; i <= 8; ++i)', adapter)
        self.assertIn('for (int i = 0; i < 8; ++i)', adapter)
        self.assertIn('void armHighlighter(const QColor& next)', adapter)
        self.assertIn('if (highlightArmed_) applyHighlight();', adapter)
        self.assertIn('if (eraserArmed_) eraseSelectedHighlights();', adapter)
        self.assertIn('// Journal watermarks/stamps are often rotated native PDF text.', adapter)
        self.assertIn('// Same horizontal-only selection rule as the colored marker.', adapter)
        self.assertNotIn('for (const auto& point : quad) clean << point;', adapter)
        self.assertIn('setHighlightArmed(false);\n        selectText(); // Remain in ordinary native text selection after the click.', adapter)
        self.assertIn('selectionEnd_ = end;', adapter)
        self.assertNotIn('if (ready && highlightArmed_) applyHighlight();', adapter)
        self.assertIn('constexpr pdf::PDFReal kHighlightOpacity = 0.36;', adapter)
        self.assertIn('setAnnotationOpacity(ref, kHighlightOpacity)', adapter)
        self.assertIn('setAnnotationFillOpacity(ref, kHighlightOpacity)', adapter)
        self.assertLess(adapter.index('setAnnotationOpacity(ref, kHighlightOpacity)'),
                        adapter.index('setAnnotationFillOpacity(ref, kHighlightOpacity)'))
        self.assertLess(adapter.index('setAnnotationFillOpacity(ref, kHighlightOpacity)'),
                        adapter.index('updateAnnotationAppearanceStreams(ref)'))
        self.assertIn('getFillOpacity()', smoke)
        self.assertIn('getStrokeOpacity()', smoke)
        self.assertIn('Native highlight fill opacity must match its saved appearance', smoke)
        self.assertIn('setAnnotationQuadPoints(edit.ref, edit.remainder)', adapter)
        self.assertIn('const bool sameColor', adapter)
        self.assertIn('const auto& quads = old->getHiglightArea().getQuadrilaterals()', adapter)
        self.assertIn('modifier.getBuilder()->removeAnnotation(page->getPageReference(), edit.ref)', adapter)
        self.assertIn('bool beginTextBoxDrag(QMouseEvent* event)', adapter)
        self.assertIn('void finishTextBoxDrag(const QPoint& to)', adapter)
        self.assertIn('manager->setAnnotationRectangle(annotation, pageRect)', adapter)
        self.assertIn('manager->selectAnnotation(boxReference_, true)', adapter)
        self.assertIn('pageRect = pageRect.intersected(crop)', adapter)
        self.assertIn('boxPreview_->setGeometry(next.toAlignedRect())', adapter)
        self.assertNotIn('manager->mousePressEvent(draw_, event)', adapter)
        self.assertNotIn('manager->mouseMoveEvent(draw_, static_cast<QMouseEvent*>(event))', adapter)
        self.assertNotIn('manager->mouseReleaseEvent(draw_, static_cast<QMouseEvent*>(event))', adapter)
        self.assertIn('manager->isAnnotationSelected(item.annotation->getSelfReference())', adapter)
        # Removing one quad from a multi-line highlight must keep the
        # annotation and its untouched lines. Only remove the PDF annotation
        # entirely when no quadrilaterals remain.
        self.assertIn('getHiglightArea().getQuadrilaterals()', adapter)
        self.assertIn('setAnnotationQuadPoints(edit.ref, edit.remainder)', adapter)
        self.assertIn('updateAnnotationAppearanceStreams(edit.ref)', adapter)
        self.assertIn('if (edit.remainder.isEmpty())', adapter)
        self.assertIn('removeAnnotation(page->getPageReference(), edit.ref)', adapter)
        self.assertIn('for (const QRectF& erased : erasedBands)', adapter)
        self.assertIn('static QList<QRectF> coalesceTextBands(QList<QRectF> fragments)', adapter)
        self.assertIn('const QList<QRectF> joined = coalesceTextBands(std::move(bands));', adapter)
        self.assertIn('erasedBands = coalesceTextBands(std::move(erasedBands));', adapter)
        self.assertEqual(adapter.count('coalesceTextBands(std::move('), 2)
        self.assertIn('const qreal lo = erased.left() - 0.20', adapter)
        self.assertIn('const qreal snap = qMin(6.0, qMax(0.8, 0.48 * original.height()))', adapter)
        self.assertIn('overlap.width() >= 0.82 * original.width()', adapter)
        self.assertIn('if (fullQuad) {', adapter)
        self.assertIn('remainingX.clear();', adapter)
        self.assertIn('selectedChars=%4 remnants=%5', smoke)
        self.assertIn('markedBeforeErase = ann->getHiglightArea().getPath().boundingRect().normalized()', smoke)
        self.assertIn('const QPoint wholeStart =', smoke)
        self.assertIn('const QPoint wholeEnd =', smoke)
        self.assertIn('characters[lastMarkedGlyph].boundingBox.boundingRect().center()', smoke)
        self.assertIn('Recolor/Undo did not restore original green highlight before erase', smoke)
        self.assertIn('Could not find original saved highlight glyph range', smoke)
        self.assertIn('const QRectF now = ann->getHiglightArea().getPath().boundingRect().normalized();', smoke)
        self.assertIn('Expanded recolor Undo changed original highlight geometry', smoke)
        self.assertIn('Reader phase: expanded recolor waits for committed pink geometry', smoke)
        self.assertIn('auto expandedPinkCommitted = [&]()', smoke)
        self.assertIn('bounds.right() > initialGreenBounds.right() + 2.0', smoke)
        self.assertIn('qAbs(rgb[1] - 179.0 / 255.0) < 0.02', smoke)
        self.assertIn('if (!waitFor(expandedPinkCommitted))', smoke)
        self.assertNotIn('if (!waitFor([&] { return annotations(pdf::AnnotationType::Highlight) == 1; }))\n        return fail("Old plus new text was not recolored', smoke)
        self.assertIn('initialGreenBounds', smoke)
        self.assertIn('manager->canDeleteAnnotation(item)', adapter)
        self.assertIn('item.annotation->getType() != pdf::AnnotationType::Highlight', adapter)
        self.assertIn('LunaVerticalAutoscrollMarker', adapter)
        self.assertIn('if (mouse->button() == Qt::MiddleButton)', adapter)
        self.assertIn('scroll->setValue(qBound(scroll->minimum()', adapter)
        self.assertIn('autoscrollTimer_.setInterval(16)', adapter)
        self.assertIn('QPolygon down;', adapter)
        # The PDF4QT native tools stay intact for backwards-compatible Insert menus.
        self.assertIn('checked("actionCreateTextHighlight")', adapter)
        self.assertIn('checked("actionStickyNoteComment")', adapter)

    def test_pinned_editor_page_commit_survives_focus_out(self):
        overlay = (ROOT / 'tools/apply_overlay.py').read_text(encoding='utf-8')
        native = (ROOT / 'experiments/native_tabs/prepare.py').read_text(encoding='utf-8')
        workflow = (ROOT / '.github/workflows/build-windows.yml').read_text(encoding='utf-8')
        # Run #225: a second pristine-upstream check rejected earlier edits.
        # Only native-session prepare.py may patch the Editor, AFTER its
        # replace() function validates the pinned unmodified original.
        self.assertNotIn('native_editor.write_bytes(', overlay)
        self.assertNotIn('"Pdf4QtLibGui/pdfeditormainwindow.cpp":', overlay)
        self.assertIn("native_editor = 'Pdf4QtLibGui/pdfeditormainwindow.cpp'", native)
        self.assertIn("replace(native_editor, '#include <QSpinBox>'", native)
        self.assertIn("const int requestedPage = m_pageNumberSpinBox->value() - 1;", native)
        self.assertIn("const QSignalBlocker noFocusOutReentry(m_pageNumberSpinBox);", native)
        self.assertIn("m_programController->getPdfWidget()->getDrawWidgetProxy()->goToPage(requestedPage);", native)
        self.assertLess(native.index("replace('Pdf4QtLibGui/pdfeditormainwindow.cpp',"),
                        native.index("replace(native_editor, '#include <QSpinBox>'"))
        self.assertIn("python tools/apply_overlay.py pdf4qt", workflow)
        self.assertIn("python -B experiments/native_tabs/prepare.py pdf4qt", workflow)
        self.assertLess(workflow.index("python tools/apply_overlay.py pdf4qt"),
                        workflow.index("python -B experiments/native_tabs/prepare.py pdf4qt"))

    def test_move_uses_fresh_pdf_a_card_after_memo_and_search(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        # Windows #229 proved a *different* paper was moved after the memo
        # edit: sourceOpenAtMove=false, original A still present, Moved/A absent.
        # A card's QRect saved before memo/search is never a valid move target.
        old = 'integrationClick(host, list->viewport(), card.center(), true)'
        self.assertNotIn(old, tabs)
        for token in (
            'moveList = integrationList(host, sourceAForMove, &movePaper)',
            'moveList->scrollToItem(movePaper, QAbstractItemView::PositionAtCenter)',
            'const QPoint movePoint = moveList->visualItemRect(movePaper).center()',
            'moveList->itemAt(movePoint) == movePaper',
            'DocumentClaim::identity(movePaper->data(Qt::UserRole).toString())',
            'result["moveClickedExpectedCard"] = movingExpectedCard',
            'integrationRequire(movingExpectedCard, "Move target changed after memo/list refresh")',
            'integrationClick(host, moveList->viewport(), movePoint, true)',
            'integrationRequire(moveReopened, "PDF move did not reopen the same A tab")',
        ):
            self.assertIn(token, tabs, token)
        self.assertLess(tabs.index('moveList = integrationList(host, sourceAForMove, &movePaper)'),
                        tabs.index('integrationClick(host, moveList->viewport(), movePoint, true)'))
        # The verified-title rename can replace A.pdf's physical filename.
        # Selection, target and byte-equality checks must follow the active
        # tab's current source without weakening paired file move assertions.
        for token in (
            'const QString sourceAForMove=a->getProgramController()->getOriginalFileName();',
            'const QString movedPdf=moved+"/"+QFileInfo(sourceAForMove).fileName();',
            'integrationBytes(sourceAForMove)==savedA',
            'integrationBytes(movedPdf)==savedA',
            'integrationBytes(movedThumb)==originalThumb',
            '!QFileInfo::exists(sourceThumbnail)',
        ):
            self.assertIn(token, tabs, token)


    def test_page_entry_smoke_uses_real_qt_input_and_verifies_navigation(self):
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        # Windows #226 reached scroll 586/586 and displayed pages 1+2.
        # Continuous mode may show a sliver of page 1 above page 2.
        # Assert page 2 is actually visible and the viewport moved, not that
        # page 2 is the FIRST intersecting page.
        for token in (
            'pageNumber->setFocus(Qt::OtherFocusReason)',
            'pageEditor->setText(QStringLiteral("2"))',
            'key(pageNumber, Qt::Key_Return, Qt::NoModifier)',
            '&QSpinBox::editingFinished',
            'pageEntryCommits > 0',
            'std::find(pages.begin(), pages.end(), pdf::PDFInteger(1)) != pages.end()',
            'vertical->value() > beforePageEntryScroll',
            'Native page entry did not go to page two: commits=%1',
        ):
            self.assertIn(token, smoke, token)
        self.assertNotIn('pages.front() == 1', smoke)
        self.assertIn('#include <algorithm>', smoke)
        self.assertNotIn('pageNumber->setValue(2); QMetaObject::invokeMethod(pageNumber,"editingFinished"', smoke)

    def test_saved_annotation_reopen_checks_real_pdf_and_not_ui_action_state(self):
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        for token in (
            'Ctrl+S did not persist the current annotated PDF copy',
            'Ctrl+S left the original annotated PDF bytes unchanged',
            'Reader phase: reopened file annotation state independent of selected tool',
            'Annotated copy failed to fully reopen after Ctrl+S',
            'controller->canClose() && !controller->getIsBusy()',
            'sameExistingFile(controller->getOriginalFileName(), saved)',
            'Deleted annotation returned after save and reopen: highlights=%1 notes=%2',
            'Text selection mode unavailable after reopening saved annotations',
        ):
            self.assertIn(token, smoke)
        section = smoke.split('checkpoint("Reader phase: reopened file annotation state independent of selected tool")', 1)[1]
        self.assertLess(section.index('if (annotations(pdf::AnnotationType::Highlight) != 0 ||'),
                        section.index('if (!select->isChecked()) select->trigger();'))
        self.assertNotIn('controller->getDocument() && select->isChecked()', section.split('if (!select->isChecked()) select->trigger();', 1)[0])

    def test_common_zoom_editing_finished_cannot_reapply_stale_value_to_rebound_tab(self):
        source = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        # Enter commits the user's edit once. A tab rebinding can clear focus
        # again without any intervening user edit; that must not overwrite the
        # inactive document's independent zoom, scroll, or current page.
        for required in (
            'bool zoomTextDirty_ = false;',
            'connect(zoom_->lineEdit(), &QLineEdit::textEdited, this,',
            '[this](const QString&) { zoomTextDirty_ = true; });',
            '[this, commitZoom](int) { zoomTextDirty_ = false; commitZoom(); });',
            'if (!zoomTextDirty_) return;',
            'zoomTextDirty_ = false;',
            'commitZoom();',
        ):
            self.assertIn(required, source, required)
        self.assertNotIn(
            'connect(zoom_->lineEdit(), &QLineEdit::editingFinished, this, commitZoom);',
            source,
        )
        self.assertLess(
            source.index('zoom_->lineEdit()->clearFocus()'),
            source.index('editor_ = &editor;'),
        )
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('Five-tab switch changed independent position or zoom', tabs)
        self.assertIn('fiveTabPositionDiagnostics', tabs)

    def test_autoscroll_does_not_register_an_application_wide_mouse_filter(self):
        adapter = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('draw_->installEventFilter(this);', adapter)
        self.assertNotIn('qApp->installEventFilter(this);', adapter)
        self.assertIn('if (!autoscrollMarker_) autoscrollMarker_ = new VerticalAutoscrollMarker(draw_);', adapter)
        self.assertIn('if (object != draw_) return false;', adapter)
        self.assertIn('native-shell-before-reader-bind', tabs)
        self.assertIn('native-editor-after-reader-prepare', tabs)

    def test_final_freetext_save_reopen_checks_disk_and_load_before_tool(self):
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        for token in (
            'Reader phase: FreeText persisted disk bytes, wait for actual reopen',
            'Ctrl+S did not invoke native FreeText save',
            'Native FreeText changes were not persisted by Ctrl+S',
            'LUNA FreeText persisted document did not reopen: document=%1 busy=%2',
            'Native text-selection tool unavailable after FreeText reopen',
            'readFile(saved) == preFreeTextSave',
            'controller->canClose() && !controller->getIsBusy()',
        ):
            self.assertIn(token, smoke)
        section = smoke.split('checkpoint("Reader phase: FreeText persisted disk bytes, wait for actual reopen")', 1)[1]
        section = section.split('checkpoint("Reader phase: native print dialog open and cancel")', 1)[0]
        self.assertIn('controller->closeDocument();', section)
        self.assertIn('controller->openDocument(saved);', section)
        self.assertIn('annotations(pdf::AnnotationType::FreeText) != 1', section)
        self.assertIn('if (!select->isChecked()) select->trigger();', section)
        self.assertNotIn('controller->getDocument() && select->isChecked() && window.isEnabled()', section)
        self.assertLess(section.index('annotations(pdf::AnnotationType::FreeText) != 1'),
                        section.index('if (!select->isChecked()) select->trigger();'))

    def test_v297_pinned_marker_palette_and_trailing_search_print(self):
        source = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        # Upstream PDF4QT owns actual undo/redo and text selection. LUNA only
        # moves shell UI actions; hidden swatches must never erase PDF markup.
        for token in (
            'annotations/pinnedHighlightSwatches',
            'annotations/customHighlightColor',
            'QStringList pinnedMarkerIds()',
            'void savePinnedMarkerIds(const QStringList& ids)',
            'LunaPinnedMarkerMenu', 'LunaPinnedMarkerChoice%1',
            'LunaPinnedCustomMarker', 'LunaRegisterCustomMarker',
            'LunaAddToolbarMarker',
            'markerButton_->setPopupMode(QToolButton::InstantPopup);',
            'savePinnedMarkerIds(ids);',
            'LunaHighlightCustomSwatch',
            'void rebuild()',
            'add("actionUndo"); add("actionRedo");',
            'LunaReaderUnsavedStatus',
            'hasUnsavedChanges()',
            'LunaToolbarRightSpacer', 'QSizePolicy::Expanding',
            'LunaToolbarRightActions', 'LunaRightSearch', 'LunaRightPrint',
            'searchButton_->setDefaultAction(nativeAction(*editor_,"actionFind"));',
            'printButton_->setDefaultAction(nativeAction(*editor_,"actionPrint"));',
        ):
            self.assertIn(token, source, token)
        # Anchored right actions come after every user-selected swatch and
        # the elastic spacer, not between print and the colored pens.
        view = source.split('    void rebuild() {', 1)[1].split('    void unbind() {', 1)[0]
        self.assertLess(view.index('for (const QString& id:ids)'), view.index('bar_->addAction(markerButtonAction_)'))
        self.assertLess(view.index('bar_->addAction(markerButtonAction_)'), view.index('bar_->addAction(spacerAction_)'))
        self.assertLess(view.index('bar_->addAction(spacerAction_)'), view.index('bar_->addAction(rightGroupAction_)'))
        self.assertNotIn('bar_->addAction(separators_[3]); add("actionFind"); add("actionPrint");', view)
        self.assertIn('LunaPinnedMarkerMenu', (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8'))

    def test_highlight_palette_uses_eight_one_click_marker_tools(self):
        adapter = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        self.assertIn('LunaHighlightPalette', adapter)
        for label, hex_color in (
            ('노란색', '#FFE049'), ('초록색', '#A3E6A4'),
            ('분홍색', '#FFB3CF'), ('파란색', '#9FCAFF'),
            ('주황색', '#FFC58A'), ('보라색', '#C7B2FF'),
            ('민트색', '#A3E8DF'), ('회색', '#CED4DE'),
        ):
            self.assertIn('{"' + label + '", "' + hex_color + '"}', adapter)
        self.assertIn('connect(palette, &QMenu::aboutToShow', adapter)
        self.assertIn('palette->addAction(chooseColor_)', adapter)
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        self.assertIn('Reader phase: eight one-click highlight pens and recolor', smoke)
        self.assertIn('Color click without selection armed a marker or modified PDF', smoke)
        self.assertIn('Drag highlight color not written to native PDF annotation', smoke)
        self.assertIn('std::abs(components[0] - 163.0 / 255.0)', smoke)
        self.assertIn('for (qsizetype i = 0; i < expectedColors.size(); ++i)', smoke)
        self.assertIn('annotations/highlightColor', adapter)
        self.assertIn('void reloadHighlightColor()', adapter)
        self.assertIn('reloadHighlightColor(); // Other native tabs may have changed', adapter)
        self.assertIn('reloadHighlightColor();\n        auto* proxy', adapter)
        self.assertNotIn('add("LunaHighlightColor")', adapter)
        self.assertIn('class HighlightSwatchIcon final', adapter)
        self.assertIn('LunaHighlightSwatch%1', adapter)
        self.assertIn('syncSwatches();', adapter)
        self.assertIn('printButton_->setDefaultAction(nativeAction(*editor_,"actionPrint"));', adapter)
        self.assertIn('QPolygonF nib;', adapter)
        self.assertIn('void armEraser()', adapter)
        self.assertIn('eraser_->setCheckable(false);', adapter)
        self.assertIn('swatch->setCheckable(false);', adapter)
        self.assertIn('if (eraserArmed_) eraseSelectedHighlights();', adapter)
        self.assertNotIn('if (ready && eraserArmed_) eraseSelectedHighlights();', adapter)
        self.assertIn('auto* controller = window_.getProgramController();', adapter)
        self.assertIn('if (source == lastDocumentSource_) return;', adapter)
        self.assertIn('eraserArmed_ = false; eraser_->setChecked(false);', adapter)
        self.assertNotIn('eraser_->setEnabled(false);', adapter)

    def test_selection_overlay_keeps_native_text_and_bridges_visual_word_gaps(self):
        source = (ROOT / 'tools/apply_performance.py').read_text(encoding='utf-8')
        # The exact pinned Git blob is verified through the shared guard,
        # including the separately verified inline-script patch.
        self.assertIn('verify_pinned_text_layout(normalized)', source)
        self.assertIn('PINNED_BLOB_SHA1', source)
        self.assertIn('git_blob_sha(upstream.encode(\'utf-8\')) != PINNED_BLOB_SHA1', source)
        from tools.patch_script_text_layout import PINNED_BLOB_SHA1
        self.assertEqual(PINNED_BLOB_SHA1, 'a50aeb3ca241f41bd54c4d9d49bd5682f1bed2b8')
        self.assertIn('LunaSelectionBand', source)
        self.assertIn('const qreal gap = qMax(0.0', source)
        self.assertIn('gap <= qMin(gapLimit, 0.55 * h)', source)
        self.assertIn('gapLimit = 4.0 * qAbs(matrix.m11())', source)
        self.assertIn('path.setFillRule(Qt::WindingFill);', source)
        self.assertIn('painter->setPen(Qt::NoPen);', source)
        self.assertIn('block.getCharacterRangeBoundingPath', source)
        self.assertIn('painter->drawPath(path);', source)
        self.assertIn('painter->drawRect(bridge.rect);', source)
        self.assertNotIn('painter->drawRect(band.rect);', source)
        self.assertIn('QList<LunaSelectionBand> gapBridges;', source)
        self.assertIn('qAbs(block.getAngle()) > 0.5', source)
        self.assertNotIn('getTextFromSelection(', source)
        ast.parse(source)

    def test_native_print_probe_cancels_only_owned_dialogs_not_titles(self):
        smoke = (ROOT / 'src/lunaeditorsmoke.cpp').read_text(encoding='utf-8')
        runner = (ROOT / 'tools/smoke_windows.py').read_text(encoding='utf-8')
        self.assertIn('GetWindowThreadProcessId(candidate, &process)', smoke)
        self.assertIn('thread != state.guiThread', smoke)
        self.assertIn('GetWindow(candidate, GW_OWNER)', smoke)
        self.assertIn('lstrcmpW(windowClass, L"#32770") != 0', smoke)
        self.assertIn('MAKEWPARAM(IDCANCEL, BN_CLICKED)', smoke)
        self.assertIn('PostMessageW(candidate, WM_CLOSE, 0, 0)', smoke)
        self.assertIn('if (!owned && IsWindowEnabled(state.owner)) return TRUE;', smoke)
        self.assertNotIn('lstrcmpW(title, L"Print")', smoke)
        self.assertNotIn('MAKEWPARAM(IDOK,', smoke)
        self.assertIn('.print-probe.txt', smoke)
        self.assertIn('luna-print-probe.txt', runner)

    def test_card_author_and_memo_context_only_without_tags(self):
        source = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        for token in (
            'LunaEditPaperMemo', 'list->editItem(item);',
            'list->setEditTriggers(QAbstractItemView::NoEditTriggers)',
            'return QRect(content.left(), titleRect(r).bottom() + 7, content.width(), 24);',
            'const QRect citeArea = oneLineTitle ? citationRect(r).translated(0, -19) : citationRect(r);',
            'painter->drawText(citeArea, Qt::AlignLeft | Qt::AlignVCenter,',
            'lastListedAuthor(', '저자 미확인',
        ):
            self.assertIn(token, source)
        for forbidden in (
            'void editManualTags(', 'LunaEditManualTags', 'tagsRect(',
            'index.data(Qt::UserRole + 8).toStringList()',
            'library/manualTags/', 'tags_.insert(', 'bool editorEvent(',
        ):
            self.assertNotIn(forbidden, source)
        self.assertIn('Removed tags or accidental paper memo edit triggers returned', source)

    def test_vertical_cards_stack_full_width_image_title_citation_memo(self):
        source = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        stylesheet = (ROOT / 'src/lunalibrary.qss').read_text(encoding='utf-8')
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        for token in (
            'static constexpr int kCardHeight = 322',
            'list->setViewMode(QListView::ListMode);',
            'list->setFlow(QListView::TopToBottom);',
            'list->setWrapping(false);',
            'list->setSpacing(0);',
            'static QRect thumbnailRect(const QRect& r)',
            'static QRect titleRect(const QRect& r)',
            'static QRect citationRect(const QRect& r)',
            'static QRect memoRect(const QRect& r)',
            'return QRect(content.left(), r.top() + 14, content.width(), height);',
            'return QRect(content.left(), thumbnailRect(r).bottom() + 13, content.width(), 45);',
            'return QRect(content.left(), titleRect(r).bottom() + 7, content.width(), 24);',
            'return QRect(content.left(), citationRect(r).bottom() + 16, content.width(), 26);',
            'titleFont.setWeight(QFont::Bold);',
            'for (int row = 0; row < 2; ++row)',
            'title.mid(line.textStart()).trimmed()',
            'titleMetrics.elidedText(visibleText, Qt::ElideRight, heading.width())',
            'luna::Bibliography::lastListedAuthor(',
            'QFontMetrics(captionFont).elidedText(metadata, Qt::ElideRight, citeArea.width())',
            'if (!memo.trimmed().isEmpty())',
            'painter->drawLine(content.left(), note.top() - 8, content.right(), note.top() - 8)',
            'readerIcon(QStringLiteral("memo-inline"))',
            'const QRect favorite = favoriteRect(r);',
            'const QSize fitted = image.size().scaled(frame.size(), Qt::KeepAspectRatio)',
            'QPainterPath clip;',
        ):
            self.assertIn(token, source, token)
        for forbidden in (
            'setViewMode(QListView::IconMode)',
            'setWrapping(true)',
            'return QRect(r.left() + 14, r.top() + 13, 96, 113);',
            'const QRect content = textRect(r);',
        ):
            self.assertNotIn(forbidden, source)
        self.assertIn('card.height() == 322 && list->viewMode() == QListView::ListMode', tabs)
        self.assertIn('card.top() + 293', tabs)
        self.assertIn('headingFont.setPixelSize(18)', source)
        self.assertIn('QLabel#LunaLibraryTitle { color:@NAVY@; font-family:"Malgun Gothic"; font-size:18px;', stylesheet)
        self.assertIn('brandFont.setPixelSize(20)', source)
        self.assertIn('list->setEditTriggers(QAbstractItemView::NoEditTriggers)', source)
        self.assertIn('list->editItem(item);', source)

    def test_horizontal_drag_ignores_rotated_watermark_in_native_selection(self):
        script = (ROOT / 'tools/apply_performance.py').read_text(encoding='utf-8')
        for token in (
            'PDFTextLayout::createTextSelection(',
            'const QRectF dragRegion = QRectF(point1, point2).normalized()',
            'dragIntersectsHorizontalText && qAbs(block.getAngle()) > 2.0',
            '++blockId;',
            'source = source[:select_start] + selector + source[select_end:]',
        ):
            self.assertIn(token, script)
        ast.parse(script)

    def test_approved_folder_icon_pack_and_portable_id_metadata(self):
        import base64
        import hashlib
        import json
        import zlib
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        guide = (ROOT / 'USER_GUIDE_KO.md').read_text(encoding='utf-8')
        overlay = (ROOT / 'tools/apply_overlay.py').read_text(encoding='utf-8')
        encoded = (ROOT / 'assets/folder_icons/svg_bundle.b85').read_text().strip()
        payload = zlib.decompress(base64.b85decode(encoded))
        self.assertEqual(hashlib.sha256(payload).hexdigest(),
                         '37244af73e35e0925d2347a9dc7657ba3bd3a52d87b2d7dc1d300efe99496c8a')
        artworks = json.loads(payload)
        self.assertEqual(len(artworks), 21)  # 20 independent SVGs plus importance overlay
        self.assertIn('importance_overlay.svg', artworks)
        for i, icon_id in enumerate((
            'general', 'important', 'favorite', 'research', 'project',
            'review', 'mechanism', 'synthesis', 'spectroscopy', 'computational',
            'data', 'reference', 'ideas', 'drafting', 'completed', 'shared',
            'external', 'archive', 'private', 'temporary'
        ), 1):
            svg = artworks[f'{i:02d}_{icon_id}.svg']
            self.assertIn('<svg xmlns="http://www.w3.org/2000/svg"', svg)
            self.assertIn('{"' + icon_id + '","', library)
            self.assertIn(':/luna/folders/', library)
        for token in (
            'LUNA.folder.json', 'class LunaFolderModel final',
            'LunaFolderIconPicker', 'LunaFolderIconOption_%1',
            'QGridLayout', 'QSize(44, 44)', 'QSize(20, 20)',
            'LunaChangeFolderIcon', 'LunaResetFolderIcon',
            'void refreshVisibleFolderIcons()', 'folderIconPoll_->setInterval(3000)',
            'bool saveFolderIcon(const QString& folder, const QString& iconId, QString* error)',
            'bool resetFolderIcon(const QString& folder, QString* error)',
            'QSaveFile output(path)', 'output.setDirectWriteFallback(false)',
            'output.write(contents) != contents.size() || !output.commit()',
            'if (!allowedIconFolder(folder, error)) return false;',
            'const QString relative = QDir(root_).relativeFilePath(canonical);',
            'file.isSymLink()', 'model_->refreshFolderIcon(model_->index(folder));',
            'Folder UUID changed while switching icon preset',
            'Synced folder metadata did not resolve iconId on another path',
            'Folder icon reset altered PDF or thumbnail files',
        ):
            self.assertIn(token, library)
        self.assertIn('luna_folder_icons.qrc luna_symbol_icons.qrc)', overlay)
        self.assertIn("'<RCC><qresource prefix=\"/luna/folders\">'", overlay)
        self.assertIn("'<RCC><qresource prefix=\"/luna/symbols\">'", overlay)
        self.assertIn('b85decode(encoded)', overlay)
        self.assertIn('MYBOX', guide)
        self.assertIn('LUNA.folder.json', guide)
        self.assertNotIn('LUNA.folder-icon.png', library)
        self.assertNotIn('IconResource=', library)
        self.assertNotIn('MYBOX_TOKEN', library)
        ast.parse(overlay)

    def test_native_tabs_memo_requires_context_menu_not_left_click(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        self.assertIn('phase("context-only memo, search and paired move")', tabs)
        self.assertIn('Accidental left click opened memo editor', tabs)
        self.assertIn('openContextMemo()', tabs)
        self.assertIn('LunaEditPaperMemo', tabs)
        # The live paper list can rebuild while sidecars sync. Resolve its
        # current card/viewport before the real Win32 right-click instead of
        # requiring the removed stale card-coordinate expression.
        self.assertIn('integrationList(host, a->getProgramController()->getOriginalFileName(), &currentCard)', tabs)
        self.assertIn('const QRect liveCard = list->visualItemRect(paper);', tabs)
        self.assertIn('list->viewport()->rect().contains(currentMemoLocation)', tabs)
        self.assertIn('integrationClick(host, list->viewport(), currentMemoLocation, true)', tabs)
        self.assertIn('integrationType(QStringLiteral("초기 메모")) && integrationKey(VK_RETURN)', tabs)
        self.assertIn('return liveMemo(QStringLiteral("초기 메모"));', tabs)
        self.assertIn('liveMemo(memo)', tabs)
        self.assertIn('localSettingsMatch', tabs)
        self.assertNotIn('Inline memo editor did not focus', tabs)
        self.assertNotIn('Memo edit mouse input failed', tabs)
        self.assertIn('menu.addAction(item->data(Qt::UserRole + 4).toString().trimmed().isEmpty()', library)
        self.assertIn('? QStringLiteral("메모 추가…") : QStringLiteral("메모 편집…")', library)
        self.assertNotIn('QStringLiteral("메모 추가")', library)
        self.assertIn('Empty paper memo painted a prompt or divider in card/list', library)
        self.assertIn('Saved paper memo did not paint in card/list', library)
        self.assertIn('list->setEditTriggers(QAbstractItemView::NoEditTriggers)', library)
        self.assertIn('list->editItem(item);', library)

    def test_1000_pdf_incremental_scanner_is_bounded_and_diagnostic(self):
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        start = library.index('    void scanBatch(bool all) {')
        end = library.index('    void openItem(', start)
        scan = library[start:end]
        self.assertIn('batchClock.elapsed() < 25', scan)
        self.assertIn('const QIcon fileIcon = style()->standardIcon(QStyle::SP_FileIcon);', scan)
        self.assertIn('if (wasUpdating) list->setUpdatesEnabled(false);', scan)
        self.assertIn('if (wasUpdating) list->setUpdatesEnabled(true);', scan)
        self.assertIn('if (complete) selectActiveCard();', scan)
        self.assertEqual(scan.count('selectActiveCard();'), 1)
        self.assertIn('list->count() == 1000 && !library->folderTimer_->isActive(); }, 15000', library)
        # #232: selected parent and count badges exclude nested PDFs;
        # All Documents still enumerates nested 1000-PDF fixtures.
        self.assertIn('library->model_->pdfCount(countRoot) == baselineCount &&', library)
        self.assertIn('library->model_->pdfCount(subfolder.path()) == 1', library)
        self.assertIn('Child PDF changed parent direct count or missed child count', library)
        self.assertIn('checkpoint("scan-parent-direct")', library)
        self.assertIn('Parent folder included child PDFs', library)
        self.assertIn('library->scanAll();', library)
        self.assertIn('library->allPdfs_->count() == 1001 &&', library)
        self.assertIn('All Documents missed nested 1000 PDFs', library)
        self.assertIn('Parent folder omitted its own local PDF', library)
        self.assertIn('Library did not recover after nested 1000-PDF directory removal', library)
        self.assertNotIn('Parent folder did not include the 1000 child PDFs', library)
        self.assertNotIn('Child PDF did not increment its own folder and every ancestor', library)
        self.assertLess(
            library.index('return fail("Parent folder included child PDFs")'),
            library.index('return fail("Library did not recover after nested 1000-PDF directory removal")')
        )
        self.assertIn('longestGuiGapMs=%4 beats=%5', library)
        self.assertIn('if (longestGap > 1000)', library)
        self.assertIn('searchMs > 1000', library)
        self.assertIn('if (visible != 1', library)

    def test_large_si_open_defers_nonessential_work_until_after_first_render(self):
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        page_grid = (ROOT / 'src/lunapagegrid.h').read_text(encoding='utf-8')
        for token in (
            'const bool deferForLargePdf = !force && catalog && catalog->getPageCount() >= 80;',
            'delay->start(1200);',
            'if (force) if (auto* pending = delayedCitations_.value(identity, nullptr))',
            'pending->start(0);',
            'delayedCitations_.remove(identity);',
            'bibliography-first-page-worker',
            'bibliography-worker-dispatch',
            'worker->start(QThread::LowPriority)',
            'bibliography_.enrichFromFirstPage(identity, *result)',
        ):
            self.assertIn(token, library, token)
        for token in (
            'if (model() == native.model() && selectionModel() == native.selectionModel()) return;',
            'pendingModelSize_ = true;',
            'if (!isVisible()) return;',
            'if (isVisible()) {',
            'thumbnailSize_(previewHeight);',
            'pendingModelSize_ = false;',
        ):
            self.assertIn(token, page_grid, token)

    def test_public_si_performance_probe_keeps_only_numeric_timings(self):
        probe = (ROOT / 'tools/probe_research_windows.py').read_text(encoding='utf-8')
        ast.parse(probe)
        for token in (
            'LUNA_PERF="1"',
            'capture_output=True, text=True, errors="replace"',
            'PUBLIC_SI_TIMINGS.json',
            '"request-to-first-page-paint"',
            '"bibliography-first-page-worker"',
            '"elapsedMs": elapsed_ms',
            'completed.stderr.splitlines()',
            'SI first-page-paint metric missing',
            'SI PDF parse metric missing',
        ):
            self.assertIn(token, probe, token)
        self.assertNotIn('write_text(completed.stderr', probe)
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        self.assertIn('draw->setProperty("LunaOpenStart", performanceNow());', library)
        self.assertIn('if (qEnvironmentVariableIsSet("LUNA_PERF")) {', library)

    def test_clean_paper_list_keeps_page_preview_on_demand_only(self):
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        guide = (ROOT / 'USER_GUIDE_KO.md').read_text(encoding='utf-8')
        self.assertIn('LunaPagePreview', library)
        self.assertIn('pagePreviewAction_->setChecked(false)', library)
        self.assertIn('viewMenu->addAction(pagePreviewAction_)', library)
        self.assertIn('content->setCurrentIndex(enabled ? 1 : 0)', library)
        self.assertNotIn('mode->addTab(QStringLiteral("페이지 보기"))', library)
        self.assertIn('window.findChild<QTabBar*>(QStringLiteral("LunaContentModes"))', library)
        self.assertIn('preview->trigger()', library)
        self.assertIn('auto* preview = host.findChild<QAction*>(QStringLiteral("LunaPagePreview"))', tabs)
        self.assertIn('!host.findChild<QTabBar*>(QStringLiteral("LunaContentModes"))', tabs)
        self.assertIn('preview->trigger()', tabs)
        self.assertIn('보기 → 페이지 미리보기', guide)

    def test_v292_library_and_paper_icons_use_one_shared_header_y(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        # Navigation has an existing 7px top frame inset; the paper list used
        # 0px, so both-folded and one-folded screenshots showed the paper icon
        # approximately 7px above the adjacent library icon.
        self.assertIn('layout->setContentsMargins(7, 7, 0, 7)', library)
        self.assertIn('docs->setContentsMargins(0, 7, 1, 0)', library)
        self.assertIn('Expanded library and paper header buttons are vertically misaligned', tabs)
        self.assertIn('Side-by-side library/papers icons are vertically staggered', tabs)
        self.assertIn('visibleNavButton->mapTo(&host,', tabs)
        self.assertIn('visibleDocsButton->mapTo(&host,', tabs)
        self.assertIn('capturePanels(QStringLiteral("both-folded"), turn == 0)', tabs)
        self.assertIn('capturePanels(QStringLiteral("papers-folded"), turn == 0)', tabs)
        self.assertIn('capturePanels(QStringLiteral("both-folded-short"), turn == 0)', tabs)

    def test_v291_top_rail_alignment_and_compact_tab_contrast(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        lib = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        reader = (ROOT / 'src/lunareadertoolbar.cpp').read_text(encoding='utf-8')
        qss = (ROOT / 'src/lunalibrary.qss').read_text(encoding='utf-8')
        self.assertIn('return {192, 41};', tabs)
        self.assertIn('minimumTabSizeHint(int) const override { return {88, 41}; }', tabs)
        self.assertIn('readerIcon(QStringLiteral("tab-close"))', tabs)
        self.assertIn('tabClose_ = name == QStringLiteral("tab-close")', reader)
        self.assertIn('if (tabClose_) name = QStringLiteral("close")', reader)
        self.assertIn('#7488A0', reader)
        self.assertIn('restoreNav->setFixedWidth(28);', lib)
        self.assertIn('restoreDocs->setFixedWidth(28);', lib)
        self.assertIn('setAlignment(restoreNav, Qt::AlignHCenter)', lib)
        self.assertIn('setAlignment(restoreDocs, Qt::AlignHCenter)', lib)
        self.assertIn('Folded navigation icon lost its original rail', tabs)
        self.assertIn('Folded papers icon lost its original rail', tabs)
        self.assertIn('Folded restore moved vertically away from its original header', tabs)
        self.assertIn('QToolButton#LunaCloseTab:hover', qss)
        # The existing 41px tab/header geometry and real 10-toggle-cycle test
        # must stay intact. Do not add a floating PDF-tab restore bar.
        self.assertIn('for (int turn = 0; turn < 10; ++turn)', tabs)
        self.assertNotIn('tabs_->setCornerWidget(rail, Qt::TopLeftCorner)', tabs)

    def test_compact_tabs_and_blue_borderless_selection_contract(self):
        tabs = (ROOT / 'src/lunatabs.cpp').read_text(encoding='utf-8')
        library = (ROOT / 'src/lunalibrary.cpp').read_text(encoding='utf-8')
        style = (ROOT / 'src/lunalibrary.qss').read_text(encoding='utf-8')
        overlay = (ROOT / 'experiments/native_tabs/prepare.py').read_text(encoding='utf-8')
        self.assertNotIn('setCornerWidget(corner, Qt::TopLeftCorner)', tabs)
        self.assertIn('tabs_->setCornerWidget(addCorner, Qt::TopRightCorner)', tabs)
        self.assertIn('controls->hide();', library)
        self.assertNotIn('restoreRail->move(8, window.menuBar()->height() + 95)', library)
        self.assertIn('library->navigationFold()->layout()->addWidget(restoreNav)', library)
        self.assertIn('library->documentsFold()->layout()->addWidget(restoreDocs)', library)
        self.assertIn('setExpanding(false)', tabs)
        self.assertIn('minimumTabSizeHint(int) const override { return {88, 41}; }', tabs)
        self.assertIn('tabs_->setTabText(index, text)', tabs)
        self.assertIn('tabs_->setElideMode(Qt::ElideMiddle)', tabs)
        self.assertIn('tabs_->tabBar()->setAcceptDrops(true)', tabs)
        # Header buttons collapse panes; the hidden pane has a reader-edge restore button.
        self.assertIn('LunaNavigationCollapseButton', library)
        self.assertIn('LunaDocumentsCollapseButton', library)
        self.assertIn('LunaNavigationRestoreButton', library)
        self.assertIn('LunaDocumentsRestoreButton', library)
        self.assertIn('button->setDefaultAction(action)', library)
        self.assertIn('navigationToggle->click()', library)
        self.assertIn('documentsToggle->click()', library)
        # The native smoke must enforce collapsed-panel independence plus
        # recoverability from the reader edge, not match removed message text.
        self.assertIn('Collapsing navigation did not leave its 36px fold on the left', library)
        self.assertIn('Both folded panels did not remain in order beside the PDF', library)
        self.assertIn('Opening navigation moved the folded paper list or opened the wrong panel', library)
        self.assertIn('Inline restore did not reopen both original panel slots', library)
        self.assertIn('restoreNav->click()', library)
        self.assertIn('restoreDocs->click()', library)
        self.assertIn('QTabBar#LunaPdfTabBar::tab', style)
        self.assertIn('painter->fillPath(selectionPath', overlay)
        self.assertIn('PDFTextSelectionPainter selectionPainter(&m_textSelection)', overlay)
        self.assertIn('QEvent::ShortcutOverride || event->type() == QEvent::KeyPress', tabs)
        self.assertIn('ctrlWClosesOnlyActiveTabAndPreservesWindow', tabs)
        self.assertIn('ctrlWLastPdfLeavesEmptyLunaWindow', tabs)

if __name__ == '__main__':
    unittest.main()
