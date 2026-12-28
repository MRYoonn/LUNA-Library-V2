#!/usr/bin/env python3
"""Isolated LUNA UI overlay for the pinned public PDF4QT Editor source.

Never imports private source or documents. Refuses unexpected upstream changes.
"""
from __future__ import annotations
import argparse
import base64
import hashlib
import json
import zlib
from pathlib import Path
import sys
APPROVED_PDF_ICON_SHA256 = "7f89df11a934690f3a6bae8a9b014efdd9f73a3607f3b699e60b44b185349f0f"

PIN = "67b6b9903cb4e318803342f2d428f02e1bb124e3"
BLOBS = {
    "Pdf4QtEditor/main.cpp": "208c36b730ec158854b614e48c868e518aea5cde",
    "Pdf4QtEditor/CMakeLists.txt": "9ca656581680c7af16cee3ed35a32332e44e2dab",
}
CMAKE_ADDITION = """
# LUNA_LIBRARY_V2_TARGET_BEGIN
add_executable(LUNA luna_main.cpp lunalibrary.cpp lunareadertoolbar.cpp lunaeditorsmoke.cpp lunatabs.cpp luna_icon.rc app.qrc luna_resources.qrc luna_folder_icons.qrc luna_symbol_icons.qrc)
target_link_libraries(LUNA PRIVATE Pdf4QtLibCore Pdf4QtLibWidgets Pdf4QtLibGui
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport Qt6::Network Qt6::Svg)
if(WIN32)
    target_link_libraries(LUNA PRIVATE advapi32 shell32)
endif()
if(MSVC)
    target_compile_options(LUNA PRIVATE /utf-8)
endif()
set_target_properties(LUNA PROPERTIES
    WIN32_EXECUTABLE ON
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${PDF4QT_INSTALL_LIB_DIR}
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${PDF4QT_INSTALL_BIN_DIR})
install(TARGETS LUNA RUNTIME DESTINATION ${PDF4QT_INSTALL_BIN_DIR}
    LIBRARY DESTINATION ${PDF4QT_INSTALL_LIB_DIR})
# LUNA_LIBRARY_V2_TARGET_END
"""

# Explicit CI-only mode: exercise the real window and asynchronous PDF reader.
# A marker is written only after a one-page synthetic document has been loaded.
# Annotation persistence is checked through the native Editor actions.
SMOKE_CHECK = r'''
    if (parser.isSet(lunaGridReport)) luna::startGridProbe(mainWindow,parser.value(lunaGridReport));
    if (parser.isSet(lunaResearchReport))
    {
        if (arguments.size() != 1) return 2;
        auto* poll = new QTimer(&mainWindow);
        poll->setInterval(200);
        QObject::connect(poll, &QTimer::timeout, &mainWindow,
            [&application, &mainWindow, &parser, lunaResearchReport, poll, attempts = 0]() mutable {
                auto* controller = mainWindow.getProgramController();
                if (++attempts > 300) { application.exit(12); return; }
                if (attempts < 10 || !mainWindow.isEnabled() || !controller->getDocument()) return;
                poll->stop();
                QString error;
                const bool passed = luna::verifyResearchRoundTrip(mainWindow, parser.value(lunaResearchReport), error);
                if (!passed) mainWindow.grab().save(parser.value(lunaResearchReport) + ".failure.png");
                QSaveFile report(parser.value(lunaResearchReport));
                if (!report.open(QIODevice::WriteOnly)) { application.exit(13); return; }
                report.write(passed ? QByteArray("LUNA_RESEARCH_ROUNDTRIP_OK\n") : error.toUtf8());
                if (!report.commit()) { application.exit(13); return; }
                application.exit(passed ? 0 : 12);
            });
        poll->start();
    }
    if (parser.isSet(lunaSmokeReport))
    {
        if (arguments.size() != 1) return 2;
        auto* poll = new QTimer(&mainWindow);
        poll->setInterval(200);
        QObject::connect(poll, &QTimer::timeout, &mainWindow,
            [&application, &mainWindow, &captureHost, &parser, lunaSmokeReport, lunaLayoutOnly, poll, attempts = 0, phase = 0]() mutable {
                auto fail = [&](int code, const QByteArray& reason) {
                    mainWindow.grab().save(parser.value(lunaSmokeReport) + ".failure.png", "PNG");
                    QSaveFile diagnostic(parser.value(lunaSmokeReport));
                    if (diagnostic.open(QIODevice::WriteOnly)) {
                        diagnostic.write(reason);
                        diagnostic.commit();
                    }
                    application.exit(code);
                };
                auto* controller = mainWindow.getProgramController();
                const auto* document = controller->getDocument();
                if (++attempts >= 150) { application.exit(3); return; }
                if (attempts < 10 || !mainWindow.isVisible() || !controller->canClose() ||
                    !document || document->getCatalog()->getPageCount() != 2) return;
                if (phase == 0) {
                    poll->stop();
                    QString error;
                    if (!parser.isSet(lunaLayoutOnly) && !luna::verifyLibraryUi(mainWindow, error, parser.value(lunaSmokeReport))) { fail(5, error.toUtf8()); return; }
                    poll->start();
                    phase = 1;
                    attempts = 0;
                    return;
                }
                auto* proxy = controller->getPdfWidget()->getDrawWidgetProxy();
                if (qAbs(proxy->getZoom() - 2.0) > 0.001 || proxy->getPageLayout() != pdf::PageLayout::OneColumn) {
                    application.exit(6); return;
                }
                const double scale = mainWindow.devicePixelRatioF();
                const QSize compact(qRound(1366 / scale), qRound(768 / scale));
                const QSize wide(qRound(1920 / scale), qRound(1080 / scale));
                if (phase == 1) {
                    poll->stop();
                    QString error;
                    if (!parser.isSet(lunaLayoutOnly) && !luna::verifyEditorRoundTrip(mainWindow, parser.value(lunaSmokeReport), error)) {
                        fail(9, error.toUtf8()); return;
                    }
                    poll->start();
                    // The real Windows/QPA window was exercised above. Hosted
                    // desktops clamp top-level windows to about 1024 pixels.
                    // Render the same widget tree as a child at exact sizes;
                    // this is a Qt layout capture, not a physical display test.
                    QApplication::setQuitOnLastWindowClosed(false);
                    captureHost = std::make_unique<QWidget>();
                    captureHost->setAttribute(Qt::WA_DontShowOnScreen);
                    captureHost->resize(2048, 1536);
                    captureHost->show();
                    mainWindow.setParent(captureHost.get(), Qt::Widget);
                    mainWindow.resize(compact);
                    mainWindow.show();
                    phase = 2;
                    attempts = 0;
                    return;
                }
                if (phase == 2) {
                    if (mainWindow.size() != compact) {
                        fail(8, QString("Expected1366x768 actual%1x%2 minimumHint%3x%4")
                            .arg(mainWindow.width()).arg(mainWindow.height())
                            .arg(mainWindow.minimumSizeHint().width()).arg(mainWindow.minimumSizeHint().height()).toUtf8());
                        return;
                    }
                    poll->stop();
                    QString error;
                    if (!luna::verifyReaderToolbar(mainWindow, error, true)) { fail(10, error.toUtf8()); return; }
                    if (!mainWindow.grab().save(parser.value(lunaSmokeReport) + ".png", "PNG")) { application.exit(7); return; }
                    mainWindow.resize(wide);
                    phase = 3;
                    attempts = 0;
                    poll->start();
                    return;
                }
                if (mainWindow.size() != wide) { fail(8, "Expected1920x1080 layout size"); return; }
                poll->stop();
                QString error;
                if (!luna::verifyReaderToolbar(mainWindow, error, true)) { fail(10, error.toUtf8()); return; }
                if (!mainWindow.grab().save(parser.value(lunaSmokeReport) + ".wide.png", "PNG")) { application.exit(7); return; }
                QJsonObject layout;
                layout["scale"] = scale;
                layout["compactLogicalWidth"] = compact.width(); layout["compactLogicalHeight"] = compact.height();
                layout["wideLogicalWidth"] = wide.width(); layout["wideLogicalHeight"] = wide.height();
                layout["toolbarHeight"] = mainWindow.findChild<QToolBar*>(QStringLiteral("mainToolBar"))->height();
                QSaveFile layoutFile(parser.value(lunaSmokeReport) + ".layout.json");
                if (!layoutFile.open(QIODevice::WriteOnly) || layoutFile.write(QJsonDocument(layout).toJson()) < 0 || !layoutFile.commit()) { application.exit(11); return; }
                QSaveFile report(parser.value(lunaSmokeReport));
                const QByteArray marker = parser.isSet(lunaLayoutOnly) ? QByteArray("LUNA_SMOKE_LAYOUT_OK\n") : QByteArray("LUNA_SMOKE_EDITOR_ROUNDTRIP_OK\n");
                const bool saved = report.open(QIODevice::WriteOnly) &&
                    report.write(marker) == marker.size() && report.commit();
                poll->stop();
                application.exit(saved ? 0 : 4);
            });
        poll->start();
    }
'''

def git_blob(data: bytes) -> str:
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()

def verify_file(path: Path, expected: str) -> bool:
    if not path.is_file() or path.is_symlink():
        return False
    data = path.read_bytes()
    return git_blob(data) == expected or (
        b"\r\n" in data and git_blob(data.replace(b"\r\n", b"\n")) == expected)

def replace_exact(source: str, old: str, new: str) -> str:
    if source.count(old) != 1:
        raise ValueError("Unrecognized pinned PDF4QT main.cpp; stopped")
    return source.replace(old, new, 1)

def make_main(src: str) -> str:
    src = replace_exact(src,
        '#include "pdfeditormainwindow.h"',
        '#include "pdfeditormainwindow.h"\n#include "lunatabs.h"\n#include "pdfprogramcontroller.h"\n#include "pdfdrawwidget.h"\n#include "pdfdrawspacecontroller.h"\n#include "lunalibrary.h"\n#include "lunareadertoolbar.h"\n#include "lunaeditorsmoke.h"\n#include "lunagridprobe.h"')
    src = replace_exact(src,
        '#include <QCommandLineParser>',
        '#include <QCommandLineParser>\n#include <QPainter>\n#include <QPainterPath>\n#include <QPixmap>\n#include <QTimer>\n#include <QSaveFile>\n#include <QSettings>\n#include <QFileInfo>\n#include <memory>\n#include <QJsonDocument>\n#include <QJsonObject>\n#include <QJsonArray>\n#include <QToolBar>')
    src = replace_exact(src, '    pdf::PDFSettings::applyCommandLineSettingsPath(parser);',
        '    pdf::PDFSettings::applyCommandLineSettingsPath(parser);\n'
        '    if (parser.isSet(lunaGridReport)) {\n'
        '        if (parser.positionalArguments().size()!=1) return 2;\n'
        '        QSettings::setDefaultFormat(QSettings::IniFormat);\n'
        '        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QFileInfo(parser.value(lunaGridReport)).absolutePath()+"/settings");\n'
        '        QSettings(QSettings::IniFormat,QSettings::UserScope,"LUNA","LUNA Library").setValue("library/root",QFileInfo(parser.positionalArguments().front()).absolutePath());\n'
        '    }\n'
        '    if (parser.isSet(lunaCorpusReport)) {\n'
        '        if (parser.positionalArguments().size() != 1) return 2;\n'
        '        return luna::evaluatePdfCorpus(parser.positionalArguments().front(), parser.value(lunaCorpusReport));\n'
        '    }\n'
        '    if (parser.isSet(lunaLifecycleTrace)) application.setProperty("LunaLifecycleTracePath", parser.value(lunaLifecycleTrace));\n'
        '    if (parser.isSet(lunaTabsRestore) && !parser.isSet(lunaTabsReport)) return 2;\n'
        '    if (parser.isSet(lunaTabsReport)) {\n'
        '        if (parser.isSet(lunaSmokeReport) || parser.isSet(lunaResearchReport)) return 2;\n'
        '        if (parser.positionalArguments().size() != (parser.isSet(lunaTabsRestore) ? 1 : 2)) return 2;\n'
        '        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);\n'
        '        QSettings::setDefaultFormat(QSettings::IniFormat);\n'
        '        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QFileInfo(parser.value(lunaTabsReport)).absolutePath() + "/settings");\n'
        '        if (!parser.isSet(lunaTabsRestore)) QSettings(QSettings::IniFormat, QSettings::UserScope, "LUNA", "LUNA Library").setValue("library/root", QFileInfo(parser.positionalArguments().front()).absolutePath());\n'
        '    }\n'
        '    if (parser.isSet(lunaLayoutOnly) && !parser.isSet(lunaSmokeReport)) return 2;\n'
        '    if (parser.isSet(lunaSmokeReport) && parser.isSet(lunaResearchReport)) return 2;\n'
        '    if (parser.isSet(lunaSmokeReport) || parser.isSet(lunaResearchReport)) {\n'
        '        if (parser.positionalArguments().size() != 1) return 2;\n'
        '        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);\n'
        '        QSettings::setDefaultFormat(QSettings::IniFormat);\n'
        '        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,\n'
        '            QFileInfo(parser.value(parser.isSet(lunaResearchReport) ? lunaResearchReport : lunaSmokeReport)).absolutePath() + "/settings");\n'
        '        QSettings(QSettings::IniFormat, QSettings::UserScope, "LUNA", "LUNA Library").setValue("library/root",\n'
        '            QFileInfo(parser.positionalArguments().front()).absolutePath());\n'
        '    }')
    src = replace_exact(src, '    parser.addVersionOption();',
        '    parser.addVersionOption();\n'
        '    QCommandLineOption lunaCorpusReport("luna-corpus-report", "Offline PDF evidence evaluation; explicit local inputs only.", "path");\n'
        '    lunaCorpusReport.setFlags(QCommandLineOption::HiddenFromHelp); parser.addOption(lunaCorpusReport);\n'
        '    QCommandLineOption lunaGridReport("luna-grid-report", "Explicit read-only native grid render probe.", "path");\n'
        '    lunaGridReport.setFlags(QCommandLineOption::HiddenFromHelp); parser.addOption(lunaGridReport);\n'
        '    QCommandLineOption lunaLifecycleTrace("luna-lifecycle-trace", "Local opt-in window lifetime trace (no document contents).", "path");\n'
        '    lunaLifecycleTrace.setFlags(QCommandLineOption::HiddenFromHelp); parser.addOption(lunaLifecycleTrace);\n'
        '    QCommandLineOption lunaTabsReport("luna-tabs-report", "CI only: native library/tabs integration.", "path");\n'
        '    lunaTabsReport.setFlags(QCommandLineOption::HiddenFromHelp); parser.addOption(lunaTabsReport);\n'
        '    QCommandLineOption lunaTabsRestore("luna-tabs-restore", "CI only: fresh-process memo verification.");\n'
        '    lunaTabsRestore.setFlags(QCommandLineOption::HiddenFromHelp); parser.addOption(lunaTabsRestore);\n'
        '    QCommandLineOption lunaSmokeReport("luna-smoke-report",\n'
        '        "CI only: verify a two-page synthetic PDF opens, write a marker and exit.", "path");\n'
        '    lunaSmokeReport.setFlags(QCommandLineOption::HiddenFromHelp);\n'
        '    parser.addOption(lunaSmokeReport);\n'
        '    QCommandLineOption lunaResearchReport("luna-research-report", "CI only: verify the pinned public research PDF.", "path");\n'
        '    lunaResearchReport.setFlags(QCommandLineOption::HiddenFromHelp);\n'
        '    parser.addOption(lunaResearchReport);\n'
        '    QCommandLineOption lunaLayoutOnly("luna-layout-only", "CI only: scaled layout checks without modifying the PDF.");\n'
        '    lunaLayoutOnly.setFlags(QCommandLineOption::HiddenFromHelp);\n'
        '    parser.addOption(lunaLayoutOnly);')
    src = replace_exact(src, '    return application.exec();',
        SMOKE_CHECK + '\n    return application.exec();')
    src = replace_exact(src,
        'QCoreApplication::setOrganizationName("MelkaJ");',
        'QCoreApplication::setOrganizationName("LUNA");')
    src = replace_exact(src,
        'QCoreApplication::setApplicationName("PDF4QT Editor");',
        'QCoreApplication::setApplicationName("LUNA Library");')
    src = replace_exact(src,
        'QApplication::setApplicationDisplayName(QApplication::translate("Application", "PDF4QT Editor"));',
        'QApplication::setApplicationDisplayName(QStringLiteral("LUNA Library"));')
    src = replace_exact(src,
        'isLightGui = parser.isSet(lightGui);',
        'isLightGui = !parser.isSet(darkGui);')
    src = replace_exact(src,
        'QIcon appIcon(":/app-icon.svg");\n    QApplication::setWindowIcon(appIcon);',
        'QApplication::setWindowIcon(QIcon(":/luna/LUNA-Moon.ico"));')
    src = replace_exact(src,
        'pdfviewer::PDFEditorMainWindow mainWindow;\n    mainWindow.show();',
        'if (!parser.isSet(lunaGridReport)) { if (!parser.isSet(lunaSmokeReport) && !parser.isSet(lunaResearchReport)) return luna::runTabbedLibrary(parser.positionalArguments(), parser.value(lunaTabsReport), parser.isSet(lunaTabsRestore)); }\n    std::unique_ptr<QWidget> captureHost;\n    pdfviewer::PDFEditorMainWindow mainWindow;\n    luna::installLibrary(mainWindow);\n    mainWindow.show();')
    src = replace_exact(src,
        'mainWindow.getProgramController()->openDocument(arguments.front());',
        'if (!luna::openInitialDocument(mainWindow, arguments.front())) return 0;')
    return src

FONT_PROPERTIES = "Pdf4QtLibGui/pdfdocumentpropertiesdialog.cpp"
FONT_PROPERTIES_BLOB = "87b9417ad8c1eeaf8b908f36c184446bd9eb3b43"


def font_properties(source: str) -> str:
    source = replace_exact(source, "#include <stack>\n", "#include <stack>\n#include <map>\n")
    source = replace_exact(source,
        "        std::set<pdf::PDFObjectReference> usedFontReferences;",
        """        std::map<pdf::PDFObjectReference, std::set<pdf::PDFInteger>> resourcePages;
        std::map<QTreeWidgetItem*, pdf::PDFObjectReference> referencedItems;
        const auto pagesLabel = tr("Pages (font resources)");""")
    source = replace_exact(source, """                                if (usedFontReferences.count(object.getReference()))
                                {
                                    continue;
                                }
                                else
                                {
                                    usedFontReferences.insert(object.getReference());
                                }""", """                                auto& pages = resourcePages[object.getReference()];
                                const bool firstReference = pages.empty();
                                pages.insert(pageIndex + 1);
                                if (!firstReference)
                                    continue;""")
    source = replace_exact(source, """                                        int plusPos = fontName.lastIndexOf('+');""",
        """                                        const int plusPos = fontName.indexOf('+');
                                        const QString subsetPrefix = fontName.left(plusPos);
                                        const bool subset = plusPos == 6 && plusPos + 1 < fontName.size() &&
                                            std::all_of(subsetPrefix.cbegin(), subsetPrefix.cend(), [](QChar c) {
                                                return c >= QLatin1Char('A') && c <= QLatin1Char('Z');
                                            });""")
    source = replace_exact(source, "if (plusPos != -1 && plusPos < fontName.size() - 1)", "if (subset)")
    source = replace_exact(source, '                                        new QTreeWidgetItem(fontRootItem, { tr("Embedded subset"), fontDescriptor->getEmbeddedFontData() ? tr("Yes") : tr("No") });',
        """                                        new QTreeWidgetItem(fontRootItem, { tr("Embedded"), fontDescriptor->getEmbeddedFontData() ? tr("Yes") : tr("No") });
                                        new QTreeWidgetItem(fontRootItem, { tr("Subset"), subset ? tr("Yes") : tr("No") });""")
    source = replace_exact(source, "                                        m_fontTreeWidgetItems.push_back(fontRootItemPtr.release());",
        """                                        if (object.isReference())
                                            referencedItems.emplace(fontRootItem, object.getReference());
                                        else
                                            new QTreeWidgetItem(fontRootItem, { pagesLabel, QString::number(pageIndex + 1) });
                                        m_fontTreeWidgetItems.push_back(fontRootItemPtr.release());""")
    return replace_exact(source,
        "        pdf::PDFExecutionPolicy::execute(pdf::PDFExecutionPolicy::Scope::Page, indices.begin(), indices.end(), processPage);",
        """        pdf::PDFExecutionPolicy::execute(pdf::PDFExecutionPolicy::Scope::Page, indices.begin(), indices.end(), processPage);
        for (const auto& [item, reference] : referencedItems)
        {
            QStringList pages;
            for (const auto page : resourcePages.at(reference))
                pages.append(QString::number(page));
            new QTreeWidgetItem(item, { pagesLabel, pages.join(QStringLiteral(", ")) });
        }""")


def apply(root: Path, dry_run=False) -> None:
    root = root.resolve(strict=True)
    folder = root / "Pdf4QtEditor"
    main, cmake = folder / "main.cpp", folder / "CMakeLists.txt"
    for rel, sha in BLOBS.items():
        if not verify_file(root / rel, sha):
            raise ValueError("PDF4QT source pin mismatch or unsafe symlink: " + rel)
    font_source = root / FONT_PROPERTIES
    if not verify_file(font_source, FONT_PROPERTIES_BLOB):
        raise ValueError("PDF4QT document properties source pin mismatch")
    fonts_newline = b"\r\n" if b"\r\n" in font_source.read_bytes() else b"\n"
    fonts_output = font_properties(font_source.read_text(encoding="utf-8")).encode("utf-8")
    own = Path(__file__).resolve().parents[1] / "src"
    approved_pdf_icon = (own.parent / "assets/icons/LUNA-PDF-approved.ico").read_bytes()
    if len(approved_pdf_icon) != 105070 or hashlib.sha256(approved_pdf_icon).hexdigest() != APPROVED_PDF_ICON_SHA256:
        raise ValueError("Approved red PDF ICO content changed or is missing")
    files = {
        folder / "lunagridprobe.h": (own / "lunagridprobe.h").read_bytes(),
        folder / "lunatabs.cpp": (own / "lunatabs.cpp").read_bytes(),
        folder / "lunatabs.h": (own / "lunatabs.h").read_bytes(),
        folder / "lunapagegrid.h": (own / "lunapagegrid.h").read_bytes(),
        folder / "lunalibrary.cpp": (own / "lunalibrary.cpp").read_bytes(),
        folder / "lunafirstpageevidence.h": (own / "lunafirstpageevidence.h").read_bytes(),
        folder / "lunafirstpage.h": (own / "lunafirstpage.h").read_bytes(),
        folder / "lunatitleextractor.h": (own / "lunatitleextractor.h").read_bytes(),
        folder / "lunafrontmatter.h": (own / "lunafrontmatter.h").read_bytes(),
        folder / "lunabibliography.h": (own / "lunabibliography.h").read_bytes(),
        folder / "lunametadataengine.h": (own / "lunametadataengine.h").read_bytes(),
        folder / "lunametadatafetch.h": (own / "lunametadatafetch.h").read_bytes(),
        folder / "lunaupdater.h": (own / "lunaupdater.h").read_bytes(),
        folder / "lunareadertoolbar.cpp": (own / "lunareadertoolbar.cpp").read_bytes(),
        folder / "lunareadertoolbar.h": (own / "lunareadertoolbar.h").read_bytes(),
        folder / "lunaeditorsmoke.cpp": (own / "lunaeditorsmoke.cpp").read_bytes(),
        folder / "lunaperformance.h": (own / "lunaperformance.h").read_bytes(),
        folder / "lunaeditorsmoke.h": (own / "lunaeditorsmoke.h").read_bytes(),
        folder / "lunathumbnailcache.h": (own / "lunathumbnailcache.h").read_bytes(),
        folder / "lunafilemove.h": (own / "lunafilemove.h").read_bytes(),
        folder / "lunaautofilename.h": (own / "lunaautofilename.h").read_bytes(),
        folder / "lunasidecarpaths.h": (own / "lunasidecarpaths.h").read_bytes(),
        folder / "lunamanualsi.h": (own / "lunamanualsi.h").read_bytes(),
        folder / "lunalibraryattachments.h": (own / "lunalibraryattachments.h").read_bytes(),
        folder / "lunatabmoon.h": (own / "lunatabmoon.h").read_bytes(),
        folder / "lunapdfassociation.h": (own / "lunapdfassociation.h").read_bytes(),
        folder / "lunatrashundo.h": (own / "lunatrashundo.h").read_bytes(),
        folder / "lunareadercopyundo.h": (own / "lunareadercopyundo.h").read_bytes(),
        folder / "lunalocalsync.h": (own / "lunalocalsync.h").read_bytes(),
        folder / "lunadocumentclaim.h": (own / "lunadocumentclaim.h").read_bytes(),
        folder / "lunawindowrelay.h": (own / "lunawindowrelay.h").read_bytes(),
        folder / "lunasavedialog.h": (own / "lunasavedialog.h").read_bytes(),
        folder / "lunalibrary.h": (own / "lunalibrary.h").read_bytes(),
        folder / "lunalibrary.qss": (own / "lunalibrary.qss").read_bytes(),
        folder / "LUNA-Moon.ico": (own.parent / "assets/icons/LUNA-Moon.ico").read_bytes(),
        # Resource 1 = original blue EXE, 2 = red PDF document only.
        # The PDF icon is embedded; legacy auto-updaters reject standalone .ico.
        folder / "LUNA-PDF.ico": approved_pdf_icon,
        folder / "LUNA-Moon.png": (own.parent / "assets/icons/LUNA-Moon.png").read_bytes(),
        folder / "luna_icon.rc": b'1 ICON DISCARDABLE "LUNA-Moon.ico"\n2 ICON DISCARDABLE "LUNA-PDF.ico"\n',
        folder / "luna_resources.qrc": b'<RCC><qresource prefix="/luna"><file>lunalibrary.qss</file><file>LUNA-Moon.ico</file><file>LUNA-Moon.png</file></qresource></RCC>\n',
        folder / "luna_main.cpp": make_main(main.read_text(encoding="utf-8")
            .replace("\r\n", "\n")).encode("utf-8"),
    }
    icons = sorted((own.parent / "assets/icons").glob("ui-*.svg"))
    for icon in icons:
        files[folder / icon.name] = icon.read_bytes()
    files[folder / "luna_resources.qrc"] = ('<RCC><qresource prefix="/luna"><file>lunalibrary.qss</file><file>LUNA-Moon.ico</file><file>LUNA-Moon.png</file>' +
        ''.join('<file alias="icons/' + icon.name + '">' + icon.name + '</file>' for icon in icons) + '</qresource></RCC>\n').encode()
    # Original user-provided folder SVGs embedded losslessly in a small
    # text-safe resource bundle (rather than GitHub binary API attachments).
    # No conversion or repainting of the approved 20 icon designs.
    encoded = (own.parent / "assets/folder_icons/svg_bundle.b85").read_text(encoding="ascii").strip()
    uncompressed = zlib.decompress(base64.b85decode(encoded))
    if hashlib.sha256(uncompressed).hexdigest() != "37244af73e35e0925d2347a9dc7657ba3bd3a52d87b2d7dc1d300efe99496c8a":
        raise ValueError("Approved LUNA SVG icon pack checksum mismatch")
    artwork = json.loads(uncompressed)
    ids = ("general important favorite research project review mechanism synthesis "
           "spectroscopy computational data reference ideas drafting completed shared "
           "external archive private temporary").split()
    qrc_entries = []
    for number, icon_id in enumerate(ids, 1):
        name = f"{number:02d}_{icon_id}.svg"
        if name not in artwork or "<svg " not in artwork[name]:
            raise ValueError("Missing approved folder SVG: " + name)
        files[folder / name] = artwork[name].encode("utf-8")
        qrc_entries.append(f'<file alias="{icon_id}.svg">{name}</file>')
    if "importance_overlay.svg" not in artwork or len(artwork) != len(ids) + 1:
        raise ValueError("Invalid folder icon pack membership")
    files[folder / "importance_overlay.svg"] = artwork["importance_overlay.svg"].encode("utf-8")
    qrc_entries.append('<file alias="importance_overlay.svg">importance_overlay.svg</file>')
    files[folder / "luna_folder_icons.qrc"] = (
        '<RCC><qresource prefix="/luna/folders">' + ''.join(qrc_entries) +
        '</qresource></RCC>\n').encode("utf-8")
    # Original user-supplied colour symbols. Four transport-safe segments
    # reconstruct ONE checked, deterministic 40-SVG dictionary.
    symbol_root = own.parent / "assets/symbol_icons"
    symbol_encoded = "".join(
        (symbol_root / f"svg_bundle.part{i}.b85").read_text(encoding="ascii").strip()
        for i in range(1, 5))
    symbol_raw = zlib.decompress(base64.b85decode(symbol_encoded))
    if hashlib.sha256(symbol_raw).hexdigest() != "025b271e0c08746f1edac3fffa6d07fcf68fd91438b1caefe69bc519ecfa9e73":
        raise ValueError("Approved LUNA 40-symbol SVG bundle checksum mismatch")
    symbols = json.loads(symbol_raw)
    symbol_ids = ("star heart crown gem flame sparkles bookmark pin flag trophy "
                  "book flask atom microscope graduation lightbulb puzzle target network brain "
                  "check clock timer calendar hourglass refresh archive inbox send layers "
                  "moon sun coffee palette leaf gift smile music camera rocket").split()
    if set(symbols) != set(symbol_ids):
        raise ValueError("Invalid LUNA symbol membership: expected exactly 40 approved SVGs")
    symbol_qrc = []
    for symbol_id in symbol_ids:
        filename = f"symbol_{symbol_id}.svg"
        content = symbols[symbol_id]
        if not content.startswith("<?xml") or "<svg " not in content or "<script" in content.lower():
            raise ValueError("Invalid approved LUNA symbol SVG: " + symbol_id)
        files[folder / filename] = content.encode("utf-8")
        symbol_qrc.append(f'<file alias="{symbol_id}.svg">{filename}</file>')
    files[folder / "luna_symbol_icons.qrc"] = (
        '<RCC><qresource prefix="/luna/symbols">' +
        ''.join(symbol_qrc) + '</qresource></RCC>\n').encode("utf-8")
    if "LUNA_LIBRARY_V2_TARGET_BEGIN" in cmake.read_text(encoding="utf-8"):
        raise ValueError("LUNA target already applied; stopped")
    for path, data in files.items():
        if path.exists():
            raise ValueError("Refusing to overwrite existing " + str(path))
    if dry_run:
        print("[PASS] Upstream and destination gates")
        return
    source_newline = b"\r\n" if b"\r\n" in main.read_bytes() else b"\n"
    for path, data in files.items():
        if path.suffix in {".cpp", ".h"}:
            data = data.replace(b"\r\n", b"\n").replace(b"\n", source_newline)
        path.write_bytes(data)
    cmake_data = cmake.read_bytes()
    cmake_newline = b"\r\n" if b"\r\n" in cmake_data else b"\n"
    cmake.write_bytes(cmake_data.rstrip(b"\r\n") + cmake_newline * 2 +
                      CMAKE_ADDITION.encode("utf-8").replace(b"\n", cmake_newline))
    font_source.write_bytes(fonts_output.replace(b"\n", fonts_newline))
    print("[PASS] Standalone LUNA target and PDF font inventory applied")

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("pdf4qt_root", type=Path)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    try:
        apply(args.pdf4qt_root, args.dry_run)
    except (OSError, ValueError) as e:
        print("[BLOCK]", e, file=sys.stderr)
        raise SystemExit(1)
