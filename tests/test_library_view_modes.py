"""Regression contracts for LUNA Library list/card and smooth-scrolling controls."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]

class LibraryModes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cpp = (ROOT/"src/lunalibrary.cpp").read_text(encoding="utf-8")
        cls.qss = (ROOT/"src/lunalibrary.qss").read_text(encoding="utf-8")

    def test_two_display_modes_have_same_model_and_retain_user_data(self):
        for term in (
            "static constexpr int kCardHeight = 322",
            "static constexpr int kCompactHeight = 112",
            "void paintCompact(QPainter* painter",
            "readerIcon(QStringLiteral(\"memo-inline\"))",
            "static QRect compactFavoriteRect(const QRect& r)",
            "static QRect compactMemoRect(const QRect& r)",
            "void setPaperViewMode(bool compact)",
            "delegate->setCompact(compact)",
            "delegate->setCompact(compactPaperMode_)",
            "library/paperViewMode",
            "list->setViewMode(QListView::ListMode)",
            "list->setFlow(QListView::TopToBottom)",
            "list->setWrapping(false)",
            "list->setEditTriggers(QAbstractItemView::NoEditTriggers)",
            "QMetaObject::invokeMethod(list, \"doItemsLayout\", Qt::DirectConnection)",
        ):
            self.assertIn(term, self.cpp, term)
        self.assertNotIn("list->setViewMode(QListView::IconMode)", self.cpp)

    def test_one_line_citation_spacing_and_smaller_list_thumbnail(self):
        for term in (
            "const bool oneLineTitle = titleMetrics.horizontalAdvance(title) <= heading.width();",
            "oneLineTitle ? citationRect(r).translated(0, -19) : citationRect(r)",
            "const QRect thumb(r.left() + 11, r.top() + 12, thumbWidth, thumbHeight)",
            "const int left = compactTextLeft(r)",
            "const int thumbWidth = compactThumbWidth(r)",
            "qBound(34, (r.width() - 70) / 2, 72)",
            "r.top()+49, width, 20",
            "r.top()+80, left+width",
        ):
            self.assertIn(term, self.cpp, term)
        # Two-line title positions and the 112px compact-row envelope stay fixed.
        self.assertIn("static constexpr int kCompactHeight = 112", self.cpp)
        self.assertIn("titleLayout.createLine()", self.cpp)
        self.assertIn("QTextLine line = layout.createLine();", self.cpp)

    def test_narrow_document_pane_resizes_cards_and_preserves_controls(self):
        for term in (
            "if(index.data(Qt::UserRole + 10).toBool())return {1,kSIRowHeight};",
            "(index.data(Qt::UserRole + 11).toInt()>0 ? kSIFooterHeight : 0)",
            "const int height = qMin(164, qMax(48, content.width() * 2 / 3));",
            "return QRect(content.left(), thumbnailRect(r).bottom() + 13, content.width(), 45);",
            "titleMetrics.elidedText(text, Qt::ElideRight, available)",
            "QFontMetrics(captionFont).elidedText(metadata, Qt::ElideRight, width)",
            "if (!note.trimmed().isEmpty())",
            "QFontMetrics(captionFont).elidedText(note, Qt::ElideRight",
            "title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed)",
            "documents_->setMinimumWidth(145)",
            "list->setResizeMode(QListView::Adjust)",
        ):
            self.assertIn(term, self.cpp, term)

    def test_150_percent_dpi_can_fit_1366_physical_pixels_without_forced_fold(self):
        # 1366 physical pixels at 150% DPI offer ~911 logical px.
        # Retain independent expanded panes, but let narrow screens reduce
        # their minimum widths. The full native 1366x768 capture still runs.
        for contract in (
            'navigation_->setMinimumWidth(175)',
            'documents_->setMinimumWidth(145)',
            'navigationSlot_->setMinimumWidth(showNav ? 175 : foldWidth_)',
            'documentsSlot_->setMinimumWidth(showDocs ? 145 : foldWidth_)',
            'const int minWidth = (showNav ? 175 : foldWidth_) +',
            '(showDocs ? 145 : foldWidth_) + framing;',
        ):
            self.assertIn(contract, self.cpp, contract)

    def test_buttons_order_selection_and_brand_typography(self):
        for name in ("LunaListViewMode", "LunaCardViewMode"):
            self.assertIn(name, self.cpp)
            self.assertIn("QToolButton#"+name, self.qss)
        self.assertLess(self.cpp.index("titleRow->addWidget(listMode, 0, Qt::AlignVCenter);"),
                        self.cpp.index("titleRow->addWidget(cardMode, 0, Qt::AlignVCenter);"))
        self.assertLess(self.cpp.index("titleRow->addWidget(cardMode, 0, Qt::AlignVCenter);"),
                        self.cpp.index("titleRow->addWidget(addFile, 0, Qt::AlignVCenter);"))
        self.assertIn("LunaSaveOpenPdfToFolder", self.cpp)
        self.assertIn("copyOpenReaderToSelectedFolder(*viewer_)", self.cpp)
        self.assertNotIn("void importPdfs()", self.cpp)
        self.assertIn("paperViewGroup->setExclusive(true);", self.cpp)
        self.assertIn("listMode->setChecked(compactPaperMode_)", self.cpp)
        self.assertIn("cardMode->setChecked(!compactPaperMode_)", self.cpp)
        self.assertIn("background:#E3EFFF", self.qss)
        self.assertIn("headingFont.setPixelSize(18)", self.cpp)
        self.assertIn("font-size:18px; font-weight:700", self.qss)
        self.assertIn("brandFont.setPixelSize(20)", self.cpp)

    def test_icons_are_svg_and_allowlisted(self):
        whitelist=(ROOT/"tools/preflight_public.py").read_text(encoding="utf-8")
        overlay=(ROOT/"tools/apply_overlay.py").read_text(encoding="utf-8")
        self.assertIn('glob("ui-*.svg")', overlay)
        for name in ("list-mode", "card-mode"):
            svg=(ROOT/"assets/icons"/("ui-"+name+".svg")).read_text(encoding="utf-8")
            self.assertIn('<svg ', svg)
            self.assertIn('stroke="currentColor"', svg)
            self.assertIn('assets/icons/ui-'+name+'.svg', whitelist)
            self.assertIn('readerIcon(QStringLiteral("'+name+'"))', self.cpp)

    def test_paper_only_window_can_shrink_without_hidden_navigation_minimum(self):
        # Original splitter slots must remain ordered and non-collapsible.
        self.assertIn('split_->setChildrenCollapsible(false);', self.cpp)
        self.assertIn('split_->addWidget(navigationSlot_)', self.cpp)
        self.assertIn('split_->addWidget(documentsSlot_)', self.cpp)
        self.assertIn('static constexpr int foldWidth_ = 36', self.cpp)
        self.assertIn('navigationSlot_->setMinimumWidth(showNav ? 175 : foldWidth_)', self.cpp)
        self.assertIn('documentsSlot_->setMinimumWidth(showDocs ? 145 : foldWidth_)', self.cpp)
        self.assertIn('documentsSlot_->setMaximumWidth(showDocs ? 850 : foldWidth_)', self.cpp)
        self.assertIn('dock->show(); // Both folded rails remain visible', self.cpp)
        self.assertIn('const int collapsedTarget', self.cpp)
        self.assertIn('dock->setMinimumWidth(1)', self.cpp)
        self.assertIn('QTimer::singleShot(0, this, [this, dock, requested, showNav, showDocs]', self.cpp)
        self.assertIn('navigation_->setVisible(navigation_->isHidden())', self.cpp)
        self.assertIn('documents_->setVisible(documents_->isHidden())', self.cpp)

    def test_folder_is_direct_only_single_selection_and_bulk_trash(self):
        folder = self.cpp.split('void selectFolder(const QString& path)')[1].split('void scanAll()')[0]
        all_docs = self.cpp.split('void scanAll()')[1].split('void scanBatch(bool all)')[0]
        self.assertNotIn('QDirIterator::Subdirectories', folder)
        self.assertIn('group->setExclusive(false)', folder)
        self.assertIn('for (auto* button : group->buttons()) button->setChecked(false)', folder)
        self.assertIn('selection->clearSelection()', folder)
        self.assertIn('selection->setCurrentIndex(index,', folder)
        self.assertIn('Child selection left root toggled or wrong PDF list', self.cpp)
        self.assertIn('No previously captured QListWidgetItem* is referenced after this point.', self.cpp)
        self.assertIn('QTemporaryDir selectionFolder(', self.cpp)
        # The first count fixture's directory must remain alive while the
        # main native UI smoke still exercises the Qt filesystem model.
        self.assertIn('QTemporaryDir subfolder(QDir(countRoot)', self.cpp)
        self.assertIn('QFile::remove(QDir(subfolder.path()).filePath(QStringLiteral("nested.pdf")))', self.cpp)
        for phase in ('preview-enter', 'crop-enter', 'folder-icons-enter', 'hover-enter', 'memo-enter'):
            self.assertIn('checkpoint("'+phase+'")', self.cpp)
        self.assertLess(self.cpp.index('list->itemDoubleClicked(item);'),
                        self.cpp.index('QTemporaryDir selectionFolder('))
        self.assertIn('QDirIterator::Subdirectories', all_docs)
        counts = self.cpp.split('void beginRecount()')[1].split('connect(worker, &QThread::finished')[0]
        self.assertIn('result->insert(folder, result->value(folder) + 1)', counts)
        self.assertNotIn('while (folder == normalizedRoot', counts)
        for token in (
            'tree_->setSelectionMode(QAbstractItemView::SingleSelection)',
            'QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows',
            'list->setSelectionMode(QAbstractItemView::ExtendedSelection)',
            'void trashSelectedDocuments(const QStringList& selection, const QString& clicked)',
            'for (const QString& path : selection)',
            'if (paths.isEmpty()) paths = {clicked};',
            'recentUndo_.trashBatch(paths, &error)',
            'const QStringList restoredPaths = recentUndo_.pdfPaths()',
            'for (const QString& restored : restoredPaths)',
            'else if (chosen == trash) trashSelectedDocuments(contextSelection, path)',
            'selectedItems().size() > 1 || (item && item->isSelected())',
            'QStringList contextSelection;',
            'contextSelection.append(selected->data(Qt::UserRole).toString())',
            'Right-click collapsed a multi-selected PDF group',
            'void mouseReleaseEvent(QMouseEvent* e) override',
        ):
            self.assertIn(token, self.cpp, token)

    def test_icon_only_headers_and_saved_dock_width(self):
        tabs = (ROOT/'src/lunatabs.cpp').read_text(encoding='utf-8')
        for token in (
            'shelf->hide()', 'section->hide()', 'title->hide()',
            'libraryHeaderLayout->addStretch(1)',
            'titleRow->insertStretch(0, 1)',
            'QStringLiteral("library/expandedDockWidth")',
            'widthSaveTimer_.setInterval(250)',
            '!adjustingPanels_ && !navigation_->isHidden() && !documents_->isHidden()',
            'settings.setValue(QStringLiteral("library/splitter"), split_->saveState())',
            'dock->installEventFilter(library)',
            'const int storedWidth = qBound(432',
            'settings.setValue(QStringLiteral("library/expandedDockWidth"), dock->width())',
            'settings.setValue(QStringLiteral("library/expandedNavigationWidth"), expandedNavWidth_)',
            'settings.setValue(QStringLiteral("library/expandedDocumentsWidth"), expandedDocumentsWidth_)',
            'dock->setMaximumWidth(showNav && showDocs ? 850 : qMax(minWidth, collapsedTarget))',
        ):
            self.assertIn(token, self.cpp, token)
        self.assertNotIn('tabs_->setCornerWidget(rail, Qt::TopLeftCorner)', tabs)
        self.assertNotIn('LunaPanelRestoreRail', tabs)

    def test_paper_header_and_pdf_tabs_share_top_alignment_and_no_native_tab_rule(self):
        tabs = (ROOT/'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('layout->setContentsMargins(7, 7, 0, 7)', self.cpp)
        self.assertIn('layout->setContentsMargins(0, 7, 0, 0); layout->setSpacing(0)', self.cpp)
        self.assertIn('libraryHeader->setFixedHeight(41)', self.cpp)
        self.assertIn('title->setFixedHeight(41)', self.cpp)
        self.assertIn('return {192, 41};', tabs)
        self.assertIn('tabs_->tabBar()->setDrawBase(false)', tabs)
        self.assertIn('QTabBar#LunaPdfTabBar { background:#F3F6FB; border:0; border-top:0; }', self.qss)
        self.assertNotIn('setCornerWidget(corner, Qt::TopLeftCorner)', tabs)

    def test_independent_panel_collapse_controls_remain_reachable(self):
        for token in (
            'QStringLiteral("LunaNavigationCollapseButton")',
            'QStringLiteral("LunaDocumentsCollapseButton")',
            'QStringLiteral("LunaNavigationRestoreButton")',
            'QStringLiteral("LunaDocumentsRestoreButton")',
            'QStringLiteral("LunaLibraryHeader")',
            'QStringLiteral("LunaPaperHeader")',
            'QStringLiteral("LunaNavigationFold")',
            'QStringLiteral("LunaDocumentsFold")',
            'libraryHeading->layout()->addWidget(panelButton(',
            'paperHeading->addWidget(paperCollapse, 0, Qt::AlignVCenter);',
            'library->navigationFold()->layout()->addWidget(restoreNav)',
            'library->documentsFold()->layout()->addWidget(restoreDocs)',
            'void toggleNavigation()', 'void toggleDocuments()',
        ):
            self.assertIn(token, self.cpp, token)
        self.assertNotIn('QStringLiteral("LunaCombinedPanelToggle")', self.cpp)
        self.assertNotIn('addIndependentPanelButtons(corner, row)', self.cpp)
        self.assertIn('navigation_->setVisible(navigation_->isHidden())', self.cpp)
        self.assertIn('documents_->setVisible(documents_->isHidden())', self.cpp)
        search = self.cpp.split('void focusSearch() {', 1)[1].split('}', 1)[0]
        for token in ('documents_->show()', 'updateMinimum()', 'savePanelVisibility()', 'query_->setFocus()'):
            self.assertIn(token, search)

    def test_sidebar_visibility_is_persisted_independently(self):
        for panel in ('navigationExpanded', 'documentsExpanded'):
            self.assertIn(f'library/{panel}', self.cpp)
            self.assertIn(f'bool {panel}() const', self.cpp)
        self.assertIn('library->restorePanelVisibility();', self.cpp)
        self.assertIn('library/focusMode', self.cpp)
        self.assertNotIn('library->showBothPanels()', self.cpp)
        for name in ('toggleNavigation', 'toggleDocuments'):
            body = self.cpp.split(f'void {name}() {{', 1)[1].split('}', 1)[0]
            self.assertIn('savePanelVisibility();', body)
        tabs = (ROOT/'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('freshProcessSidebarAndFocusLayout', tabs)
        self.assertIn('savedSidebarLayoutForRestart', tabs)

    def test_user_configurable_default_opening_zoom_preserves_restored_view(self):
        for token in (
            'QStringLiteral("LunaDefaultOpeningZoom")',
            'QStringLiteral("기본 시작 배율 설정…")',
            'QStringLiteral("reader/defaultZoomPercent"), 200',
            "25, 500, 5, &accepted",
            "proxy->zoom(double(percent) / 100.0)",
            'if (!editor.property("LunaPreserveReopenView").toBool())',
            'preferences.sync()',
        ):
            self.assertIn(token, self.cpp, token)
        self.assertIn("c->getPdfWidget()->getDrawWidgetProxy()->zoom(zoom)", self.cpp)
        self.assertIn('window.addAction(defaultZoom)', self.cpp)
        self.assertIn('view->addAction(defaultZoom)', self.cpp)
        tabs = (ROOT/'src/lunatabs.cpp').read_text(encoding='utf-8')
        self.assertIn('findChild<QAction*>(QStringLiteral("LunaDefaultOpeningZoom"))', tabs)
        self.assertIn('view->addAction(zoom)', tabs)

    def test_background_watcher_cannot_restart_incremental_pdf_scan(self):
        self.assertIn("localSync_->filesChanged = [this] {", self.cpp)
        self.assertIn("if (folderTimer_->isActive() || allTimer_->isActive()) return;", self.cpp)
        self.assertIn("refreshFileLists();", self.cpp)
        self.assertIn("list->count() == 1000 && !library->folderTimer_->isActive()", self.cpp)

    def test_native_toolbar_geometry_uses_panel_headings_not_tab_buttons(self):
        reader = (ROOT/"src/lunareadertoolbar.cpp").read_text(encoding="utf-8")
        self.assertNotIn('QStringLiteral("LunaCombinedPanelToggle")', reader)
        for term in (
            'QStringLiteral("LunaNavigationCollapseButton")',
            'QStringLiteral("LunaDocumentsCollapseButton")',
            'QStringLiteral("LunaNavigationFold")',
            'QStringLiteral("LunaDocumentsFold")',
            'QStringLiteral("LunaLibraryHeader")',
            'QStringLiteral("LunaPaperHeader")',
            'Panel heading control is clipped or detached',
            'Toolbar overflow button overlaps a control',
        ):
            self.assertIn(term, reader, term)
        self.assertIn('controls->hide();', self.cpp)
        self.assertNotIn('addIndependentPanelButtons(documentHeader, documentRow);', self.cpp)
        self.assertNotIn('addIndependentPanelButtons(corner, row);', self.cpp)

    def test_wheel_uses_short_animation_but_not_for_touchpad(self):
        for term in (
            "class SmoothLibraryWheel final : public QObject",
            "animation_->setDuration(155)",
            "animation_->setEasingCurve(QEasingCurve::OutCubic)",
            "wheel->phase() != Qt::NoScrollPhase",
            "qBound(scrollbar->minimum(), baseline - delta, scrollbar->maximum())",
            "new SmoothLibraryWheel(navigationScroll, 58)",
            "new SmoothLibraryWheel(tree_, 58)",
            "tree_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel)",
            "new SmoothLibraryWheel(list, 96)",
            "list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel)",
        ):
            self.assertIn(term, self.cpp, term)

if __name__ == "__main__":
    unittest.main()
