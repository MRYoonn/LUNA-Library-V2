// SPDX-License-Identifier: MIT
#include "lunabibliography.h"
#include "lunatitleextractor.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QDebug>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid()) return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    luna::Bibliography store;
    // Real v298 user failure: record() generates default display provenance
    // for a never-saved target, so checking !record().isEmpty() incorrectly
    // declared every filename occupied. Only persisted data can reserve it.
    const QString missing=QStringLiteral("fresh-title-target");
    if (store.hasStoredRecord(missing)) return 201;
    const QVariantMap decorated=store.record(missing);
    if (!decorated.contains("authorsSource") || store.hasStoredRecord(missing)) return 202;
    const QString occupied=QStringLiteral("existing-bibliography-target");
    if (!store.save(occupied, {{"title",QStringLiteral("Previously Saved Paper")}}, false) ||
        !store.hasStoredRecord(occupied) || store.hasStoredRecord(missing)) return 203;

    const QString firstPage = QStringLiteral(
        "Research Article\nJ. Am. Chem. Soc. 2025, 147, 10012–10019\n"
        "Visible title\nAuthor One, Author Two\n");
    const QVariantMap parsed = luna::Bibliography::firstPageCitation(firstPage);
    if (parsed.value("journal") != QStringLiteral("J. Am. Chem. Soc.") ||
        parsed.value("year") != QStringLiteral("2025") ||
        parsed.value("volume") != QStringLiteral("147") ||
        parsed.value("page") != QStringLiteral("10012-10019")) return 19;
    const QVariantMap ange = luna::Bibliography::firstPageCitation(
        QStringLiteral("Angew. Chem. Int. Ed. 2024, 63, e202410123"));
    if (ange.value("page") != QStringLiteral("e202410123")) return 20;
    const QVariantMap wrapped = luna::Bibliography::firstPageCitation(
        QStringLiteral("Article\nJ. Am. Chem. Soc.\n2026, 148, 12050–12058"));
    if (wrapped.value("page") != QStringLiteral("12050-12058")) return 23;
    if (!luna::Bibliography::firstPageCitation(
            QStringLiteral("Supporting Information\nTable of Contents\nNo volume data")).isEmpty()) return 21;
    const QVariantMap si = luna::Bibliography::firstPageIdentity(
        QStringLiteral("Supporting Information\nCatalytic Ketyl-Olefin Cyclizations Enabled by Proton Coupled-Electron\n"
                       "Transfer\nKyle T. Tarantino, Peng Liu, Robert R. Knowles*\n"
                       "Department of Chemistry, Princeton University"));
    if (!si.isEmpty()) return 22; // SI without authoritative publication data: leave blank.
    const QVariantMap proof = luna::Bibliography::firstPageCitation(
        QStringLiteral("Nature Communications\nArticle in Press\nPhoto-enabled chemistry"));
    if (proof.value("journal") != QStringLiteral("Nature Communications") ||
        !proof.value("year").toString().isEmpty()) return 24;
    const QVariantMap proofIdentity = luna::Bibliography::firstPageIdentity(
        QStringLiteral("Nature Communications\nArticle in Press\n"
            "Photo-enabled and thioamide-directed alpha-C(sp3)-H\n"
            "carboxylation of alpha-substituted benzylamines with\n"
            "CO2 towards alpha-tertiary amino acids\n"
            "Received: 16 October 2025\nAccepted: 14 April 2026\n"
            "Jie Xu, Chang Liu, Chao-Yi Liu, Miao Peng, Yan Zhang, Ding-Hai Wang & Heng Jiang\n"));
    if (!proofIdentity.value("title").toString().contains(
            QStringLiteral("Photo-enabled and thioamide-directed")) ||
        !proofIdentity.value("authors").toString().contains(QStringLiteral("Heng Jiang")))
        return 25;
    const QString rscAuthors = QStringLiteral(
        "Hannah M. Kortman, Hao Fang, Kane A. C. Bastick, Charlotte Völkel, "
        "Dominik Oberthür, Peter H. Seeberger, Markus Perbandt and John J. Molloy");
    if (luna::Bibliography::lastListedAuthor(rscAuthors) != QStringLiteral("John J. Molloy"))
        return 26;
    if (luna::Bibliography::lastListedAuthor(
            QStringLiteral("A. Researcher, B. Contributor, C. Professor")) !=
        QStringLiteral("C. Professor")) return 27;
    if (luna::Bibliography::firstPageIdentity(
            QStringLiteral("Chemical Science\nCite this: Chem. Sci., 2026, 17, 247\n"
                           "Fused 3D boron heterocycles via EnT catalysis:\n"
                           "synthesis, modification and validation as beta-lactamase inhibitors\n"
                           "Hannah M. Kortman, Hao Fang, Kane A. C. Bastick, Charlotte Völkel,\n"
                           "Dominik Oberthür, Peter H. Seeberger, Markus Perbandt and John J. Molloy"))
        .value("authors") != QStringLiteral("John J. Molloy")) {
        // A wrapped author list is a supported common RSC case.
        return 28;
    }
    // Regression from a real user report: the PDF metadata and first extracted
    // author fragment said "Hao Fang" while the cover ends in John J. Molloy.
    const QString rscCover = QStringLiteral(
        "Chemical Science\nCite this: Chem. Sci., 2026, 17, 247\n"
        "Fused 3D boron heterocycles via EnT catalysis:\n"
        "synthesis, modification and validation as beta-lactamase inhibitors\n"
        "Hannah M. Kortman, Hao Fang, Kane A. C. Bastick, Charlotte Völkel,\n"
        "Dominik Oberthür, Peter H. Seeberger, Markus Perbandt\n"
        "and John J. Molloy*a\n");
    // RSC's real extracted reading stream inserts a, ab, c, *d, *a
    // affiliation markers inside/after names, sometimes on separate lines.
    const QString publisherStream = QStringLiteral(
        "Chemical Science\nCite this: Chem. Sci., 2026, 17, 247\n"
        "Fused 3D boron heterocycles via EnT catalysis:\n"
        "synthesis, modification and validation as beta-lactamase inhibitors\n"
        "Hannah M. Kortman,ab Hao Fang,ab Kane A. C. Bastick,a Charlotte Völkel,ab\n"
        "Dominik Oberthür,c Peter H. Seeberger,\n"
        "ab Markus Perbandt\n*d\nand John J. Molloy\n*a\n"
        "The installation of a boron unit into bioactive scaffolds continues.\n");
    if (luna::Bibliography::firstPageLastAuthor(publisherStream) !=
        QStringLiteral("John J. Molloy")) return 49;
    const QString last = luna::Bibliography::firstPageLastAuthor(rscCover);
    if (last != QStringLiteral("John J. Molloy")) return 38;
    if (luna::Bibliography::firstPageLastAuthor(QStringLiteral(
            "Chemical Science\nCite this: Chem. Sci., 2026, 17, 247\n"
            "Hannah M. Kortman, Hao Fang")).size() != 0) return 39;
    // Simulate a pre-fix version that had persisted the PDF Info author Hao Fang.
    if (!store.save("auto-rsc", {{"title", QStringLiteral("Fused 3D boron heterocycles via EnT catalysis")},
                                 {"authors", QStringLiteral("Hao Fang")},
                                 {"source", QStringLiteral("PDF metadata")}}, false)) return 40;
    if (!store.record("auto-rsc").value("authors").toString().isEmpty()) return 41;
    const QVariantMap verifiedLast{{"authors", last},
                                   {"authorEvidence", QStringLiteral("first-page-terminal-and")}};
    if (!store.enrichFromFirstPage("auto-rsc", verifiedLast) ||
        store.record("auto-rsc").value("authors") != QStringLiteral("John J. Molloy")) return 42;
    if (!store.save("manual-rsc", {{"authors", QStringLiteral("Manual Correct Author")}}, true))
        return 43;
    store.enrichFromFirstPage("manual-rsc", verifiedLast);
    if (store.record("manual-rsc").value("authors") != QStringLiteral("Manual Correct Author"))
        return 44;
    if (!store.save("new-pdf-info", {}, false)) return 45;
    store.ingest("new-pdf-info", QStringLiteral("Fused 3D boron heterocycles via EnT catalysis"),
                 QStringLiteral("Hao Fang"));
    if (!store.record("new-pdf-info").value("authors").toString().isEmpty()) return 46;
    if (!store.save("untrusted-proposal", {}, false)) return 47;
    if (store.enrichFromFirstPage("untrusted-proposal", {{"authors", QStringLiteral("Hao Fang")}}) ||
        !store.record("untrusted-proposal").value("authors").toString().isEmpty())
        return 48;
    // Seed the historical on-disk schema directly: save() now marks actual edits.
    for (const bool oldManual : {false, true}) {
        const QString id = oldManual ? QStringLiteral("legacy-manual-flag") : QStringLiteral("legacy-auto");
        QSettings legacy(QSettings::IniFormat, QSettings::UserScope, "LUNA", "LUNA Library");
        const QString key = QStringLiteral("library/bibliography/") + QString::fromLatin1(
            QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex());
        legacy.setValue(key, QVariantMap{{"title", "DNA"}, {"authors", "Hao Fang"}, {"manual", oldManual},
                                       {"source", "Manual"}, {"citation", "Keep citation"}});
        legacy.sync();
        if (!store.record(id).value("authors").toString().isEmpty()) return 50;
        if (!store.enrichFromFirstPage(id, verifiedLast)) return 51;
        if (oldManual && store.record(id).value("title") != QStringLiteral("DNA")) return 63;
        // Two reconstructed readers must retain corrected output AND original data.
        for (int restart = 0; restart < 2; ++restart) {
            luna::Bibliography reopened;
            const auto entry = reopened.record(id);
            if (entry.value("authors") != QStringLiteral("John J. Molloy") ||
                entry.value("legacyAuthors") != QStringLiteral("Hao Fang") ||
                entry.value("citation") != QStringLiteral("Keep citation")) return 52;
        }
    }
    // Editing only another field must not transfer manual ownership to the author.
    auto mixed = store.record("auto-rsc");
    mixed["title"] = QStringLiteral("Explicit human title");
    if (!store.save("auto-rsc", mixed, true) ||
        store.record("auto-rsc").value("authorsSource") != QStringLiteral("first_page_verified")) return 53;
    if (!store.save("manual-single-name", {{"authors", "Molloy"}}, true)) return 54;
    store.enrichFromFirstPage("manual-single-name", {{"journal", "Chem. Sci."}});
    if (store.record("manual-single-name").value("authors") != QStringLiteral("Molloy")) return 55;
    store.ingest("si-owned", "PDB structure validation report", "wwPDB", {{"journal", "Chem. Sci."}});
    if (!store.enrichFromFirstPage("si-owned", {{"documentKind", "supporting_information"}})) return 56;
    const auto siOwned = store.record("si-owned");
    if (!siOwned.value("title").toString().isEmpty() || !siOwned.value("journal").toString().isEmpty() ||
        siOwned.value("unverifiedSiMetadata").toMap().value("title") != QStringLiteral("PDB structure validation report")) return 57;
    store.ingest("si-owned", "Do not restore machine title", "Hao Fang");
    if (!store.record("si-owned").value("title").toString().isEmpty()) return 58;
    // A dialog opened before async extraction must not re-save its stale blank
    // author as a manual deletion when the user changes only the citation.
    const auto dialogBefore = store.record("dialog-race");
    store.enrichFromFirstPage("dialog-race", verifiedLast);
    auto dialogEdited = dialogBefore;
    dialogEdited["citation"] = QStringLiteral("Human pasted citation");
    if (!store.saveEdits("dialog-race", dialogBefore, dialogEdited)) return 59;
    const auto afterDialog = store.record("dialog-race");
    if (afterDialog.value("authors") != QStringLiteral("John J. Molloy") ||
        afterDialog.value("authorsSource") != QStringLiteral("first_page_verified") ||
        afterDialog.value("citationSource") != QStringLiteral("manual")) return 60;
    auto authorEdit = afterDialog;
    authorEdit["authors"] = QStringLiteral("Manual Correct Author");
    if (!store.saveEdits("dialog-race", afterDialog, authorEdit)) return 61;
    store.enrichFromFirstPage("dialog-race", verifiedLast);
    if (store.record("dialog-race").value("authors") != QStringLiteral("Manual Correct Author")) return 62;
    const QString sidebar = QStringLiteral("lactamase inhibitors All publication charges for this article");
    if (!store.save("sidebar-title", {{"title", sidebar}}, false)) return 64;
    if (!store.record("sidebar-title").value("title").toString().isEmpty()) return 65;
    if (!store.enrichFromFirstPage("sidebar-title", {{"title", "Fused 3D boron heterocycles via EnT catalysis"},
        {"titleSource", "pdf_metadata"}})) return 66;
    if (store.record("sidebar-title").value("legacyTitle") != sidebar ||
        store.record("sidebar-title").value("titleSource") != QStringLiteral("pdf_metadata")) return 67;
    // Unlike the record-wide flag, a legacy pasted citation has an exclusively
    // manual writer. SI classification must retain that genuine human field.
    if (!store.save("legacy-si-citation", {{"citation", "Human legacy SI reference"},
        {"journal", "Chem. Sci."}}, false)) return 68;
    store.enrichFromFirstPage("legacy-si-citation", {{"documentKind", "supporting_information"}});
    const auto legacySi = store.record("legacy-si-citation");
    if (legacySi.value("citation") != QStringLiteral("Human legacy SI reference") ||
        legacySi.value("citationSource") != QStringLiteral("manual") ||
        !legacySi.value("journal").toString().isEmpty()) return 69;
    const QVariantMap jpcb = luna::Bibliography::firstPageCitation(
        QStringLiteral("J. Phys. Chem. B 2004, 108, 5472–5476\nLow Energy Electron Interactions with Uracil"));
    if (jpcb.value("journal") != QStringLiteral("J. Phys. Chem. B") ||
        jpcb.value("year") != QStringLiteral("2004") ||
        jpcb.value("page") != QStringLiteral("5472-5476")) return 29;
    if (!luna::Bibliography::firstPageCitation(
        QStringLiteral("Supporting Information\nJ. Org. Chem. 2026, 91, 124–129")).isEmpty()) return 30;
    if (luna::Bibliography::credibleTitle(QStringLiteral("No Job Name")) ||
        luna::Bibliography::credibleTitle(QStringLiteral("Microsoft Word - SI-JOC.docx")) ||
        luna::Bibliography::credibleAuthor(QStringLiteral("as well as the energetics involved"))) return 31;
    const QVariantMap structured{
        {"title", QStringLiteral("Synthetic Paper")},
        {"authors", QStringLiteral("Author A")},
        {"journal", QStringLiteral("J. Am. Chem. Soc.")},
        {"year", QStringLiteral("2026")},
        {"volume", QStringLiteral("148")},
        {"page", QStringLiteral("15354–15363")}
    };
    const QString formatted = QStringLiteral("J. Am. Chem. Soc. 2026, 148, 15354–15363");
    if (luna::Bibliography::citation(structured) != formatted) return 2;
    if (!luna::Bibliography::citation({}).isEmpty()) return 3;

    const QString pasted = QStringLiteral("Author A, J. Am. Chem. Soc. 2026, 148, 15354–15363.");
    QVariantMap complete = structured;
    complete["citation"] = pasted;
    if (luna::Bibliography::citation(complete) != pasted) return 4;
    if (luna::Bibliography::clipboardCitation(complete) != pasted) return 301;
    if (!luna::Bibliography::clipboardCitation({}).isEmpty()) return 302;
    if (luna::Bibliography::clipboardCitation(structured) != formatted) return 303;

    QVariantMap noDoi = structured;
    const QString verifiedName = QStringLiteral("João Álvarez");
    noDoi["authors"] = verifiedName;
    noDoi["authorsSource"] = QStringLiteral("first_page_verified");
    if (luna::Bibliography::clipboardCitation(noDoi) !=
        verifiedName + QStringLiteral(", ") + formatted) return 304;
    if (luna::Bibliography::citation(noDoi) != formatted) return 305;
    if (!store.save(QStringLiteral("doi-less-clipboard"), noDoi, false) ||
        luna::Bibliography::clipboardCitation(store.record(QStringLiteral("doi-less-clipboard"))) !=
        verifiedName + QStringLiteral(", ") + formatted) return 310;

    noDoi["authorsSource"] = QStringLiteral("manual");
    if (luna::Bibliography::clipboardCitation(noDoi) !=
        verifiedName + QStringLiteral(", ") + formatted) return 306;
    noDoi["authors"] = QStringLiteral("van der Waals, João");
    if (luna::Bibliography::clipboardCitation(noDoi) != formatted) return 307;
    noDoi["senior_author_override"] = noDoi.value("authors");
    if (luna::Bibliography::clipboardCitation(noDoi) !=
        QStringLiteral("van der Waals, João, ") + formatted) return 308;
    noDoi["doi"] = QStringLiteral("10.1234/example");
    if (luna::Bibliography::clipboardCitation(noDoi) !=
        luna::Bibliography::citation(noDoi)) return 309;


    if (!store.save("before", complete)) return 5;
    store.ingest("before", QStringLiteral("Wrong Title"), QStringLiteral("Wrong Author"));
    if (store.record("before").value("title") != QStringLiteral("Synthetic Paper")) return 6;
    if (store.record("before").value("citation") != pasted) return 7;
    if (!store.relocate("before", "after") || store.record("before").value("citation") != pasted) return 8;
    if (store.record("after").value("citation") != pasted) return 9;
    if (!store.relocate("after", "before")) return 10;
    { luna::Bibliography reopened;
      if (reopened.record("before").value("authors") != QStringLiteral("Author A")) return 11;
    }
    // Local metadata import must only fill missing fields, never erase a citation.
    store.ingest("auto", QStringLiteral("Photocatalytic Coupling of Uracil Derivatives"), QStringLiteral("Alice B. Example"),
        {{"journal", QStringLiteral("J. Org. Chem.")}, {"year", QStringLiteral("2025")},
         {"volume", QStringLiteral("90")}, {"page", QStringLiteral("100–108")}});
    if (store.record("auto").value("title") != QStringLiteral("Photocatalytic Coupling of Uracil Derivatives")) return 12;
    if (luna::Bibliography::citation(store.record("auto")) !=
        QStringLiteral("J. Org. Chem. 2025, 90, 100–108")) return 13;
    if (!store.save("garbage", {{"title", QStringLiteral("No Job Name")},
                                {"authors", QStringLiteral("as well as the energetics involved")}}, false))
        return 32;
    if (!store.record("garbage").value("title").toString().isEmpty() ||
        !store.record("garbage").value("authors").toString().isEmpty()) return 33;
    if (!store.save("old-fragment", {{"title", QStringLiteral("Fused 3D boron heterocycles via EnT")},
                                      {"authors", QStringLiteral("validation as beta-lactamase inhibitors")}}, false))
        return 36;
    if (!store.record("old-fragment").value("authors").toString().isEmpty()) return 37;
    if (!store.enrichFromFirstPage("garbage", jpcb)) return 34;
    if (store.record("garbage").value("journal") != QStringLiteral("J. Phys. Chem. B") ||
        !store.record("garbage").value("title").toString().isEmpty()) return 35;
    store.ingest("invalid-year", {}, {}, {{"year", QStringLiteral("unknown")}});
    if (!store.record("invalid-year").value("year").toString().isEmpty()) return 18;
    if (!store.save("conflict", {{"citation", QStringLiteral("Keep existing")}})) return 14;
    if (store.relocate("auto", "conflict")) return 15;
    if (store.record("conflict").value("citation") != QStringLiteral("Keep existing")) return 16;
    if (store.save(QString(), structured)) return 17;

    // Scheduled module ②+④ integration: a main ACS paper may have a
    // "Supporting Information" link near the title. It is not an SI cover.
    const QString acsArticle = QStringLiteral(
        "pubs.acs.org/joc\nArticle\n"
        "Photoredox-Catalyzed Coupling of Alkyl Thiouracils\n"
        "with Strained Cycloalkenes\n"
        "Alice Researcher, Bob Chemist, Carol Scientist\n"
        "Cite This: J. Org. Chem. 2026, 91, 1234–1242\n"
        "Article Recommendations\nSupporting Information\n");
    if (luna::FrontMatter::isSupplementCover(acsArticle)) return 90;
    if (luna::TitleExtraction::isSupportingInformation({
        {"pubs.acs.org/joc",0,15,9},{"Article",0,28,9},
        {"Photoredox-Catalyzed Coupling of Alkyl Thiouracils",0,45,19},
        {"Alice Researcher, Bob Chemist",0,65,9},
        {"Cite This: J. Org. Chem. 2026, 91, 1234–1242",0,90,9},
        {"Supporting Information",0,130,9}})) return 91;
    if (luna::FrontMatter::acsTitle(acsArticle) != QStringLiteral(
            "Photoredox-Catalyzed Coupling of Alkyl Thiouracils with Strained Cycloalkenes"))
        return 92;
    if (luna::Bibliography::firstPageCitation(acsArticle).value("year") != QStringLiteral("2026"))
        return 93;
    const QString genuineSi = QStringLiteral(
        "Supporting Information\nPhotoredox-Catalyzed Coupling of Alkyl Thiouracils\n"
        "Alice Researcher, Bob Chemist\nJ. Org. Chem. 2026, 91, 1234–1242\n");
    if (!luna::FrontMatter::isSupplementCover(genuineSi) ||
        !luna::Bibliography::firstPageCitation(genuineSi).isEmpty() ||
        !luna::FrontMatter::acsTitle(genuineSi).isEmpty())
        return 94;
    if (luna::FrontMatter::isSupplementCover(
          QStringLiteral("Article Recommendations\nSupporting Information\nCite this article\n")))
        return 95;
    // ACS /Title is sometimes a printer spool job rather than a headline.
    if (luna::Bibliography::credibleTitle(QStringLiteral("jo5c01153 1..9")) ||
        luna::Bibliography::credibleTitle(QStringLiteral("ml5c00120 1..7")))
        return 96;
    if (!luna::Bibliography::credibleTitle(
          QStringLiteral("A Photoinduced Thiouracil Radical Coupling Reaction")))
        return 97;
    // RSC and Nature footers must preserve real page ranges/article numbers
    // without claiming citation-like references are the document's metadata.
    const QString rsc = QStringLiteral(
        "ChemComm\nPAPER\nSelective Photoinduced C5 Functionalization\n"
        "of Thiouracil Derivatives\nReceived 21 January 2026\n"
        "Jane Chemist, Alex Scientist\nDOI: 10.1039/D6CC00001A\n"
        "1234 | Chem. Commun., 2026, 62, 1234–1245\n");
    if (luna::FrontMatter::rscTitle(rsc) != QStringLiteral(
            "Selective Photoinduced C5 Functionalization of Thiouracil Derivatives"))
        return 98;
    const auto rscData = luna::Bibliography::firstPageCitation(rsc);
    if (rscData.value("journal") != QStringLiteral("Chemical Communications") ||
        rscData.value("year") != QStringLiteral("2026") ||
        rscData.value("page") != QStringLiteral("1234-1245"))
        return 99;
    if (!luna::FrontMatter::publisherCitation(QStringLiteral(
        "A Review of Recent Results\n1234 | Chem. Commun., 2026, 62, 1234–1245\n")).isEmpty())
        return 100;
    const auto nature = luna::Bibliography::firstPageCitation(QStringLiteral(
        "Nature Communications\nResearch Article\nSynthetic nature research\n"
        "Nature Communications | (2025) 16:12345\n"));
    if (nature.value("journal") != QStringLiteral("Nature Communications") ||
        nature.value("article_number") != QStringLiteral("12345") ||
        nature.value("volume") != QStringLiteral("16"))
        return 101;
    // A user-entered title is sacred, but an auto PDF Info title can be
    // corrected by verified publisher-cover evidence in the same PDF.
    const QVariantMap publishedTitle{
        {"title",QStringLiteral("Photoredox-Catalyzed Coupling of Alkyl Thiouracils")},
        {"titleSource",QStringLiteral("publisher_cover_verified")}};
    if (!store.save("publisher-auto", {{
        "title", QStringLiteral("Scanned Export Job Heading From An Old PDF")},
        {"titleSource",QStringLiteral("pdf_metadata")}}, false))
        return 102;
    if (!store.enrichFromFirstPage("publisher-auto",publishedTitle) ||
        store.record("publisher-auto").value("title") !=
        QStringLiteral("Photoredox-Catalyzed Coupling of Alkyl Thiouracils") ||
        store.record("publisher-auto").value("titleSource") !=
        QStringLiteral("publisher_cover_verified"))
        return 103;
    if (!store.save("publisher-manual", {{
        "title",QStringLiteral("Human Corrected Exact Chemical Title")}},true))
        return 104;
    store.enrichFromFirstPage("publisher-manual", publishedTitle);
    if (store.record("publisher-manual").value("title") !=
        QStringLiteral("Human Corrected Exact Chemical Title")) return 105;
    const QVariantMap natureArticle{{"journal",QStringLiteral("Nature Communications")},
        {"year",QStringLiteral("2025")},{"article_number",QStringLiteral("12345")}};
    if (!store.enrichFromFirstPage("nature-article", natureArticle) ||
        store.record("nature-article").value("article_number") != QStringLiteral("12345"))
        return 106;

    // PDF4QT y-order can place a sidebar SI hyperlink above the article
    // masthead; its first row alone must NOT turn the article into SI.
    if (luna::FrontMatter::isSupplementCover(QStringLiteral(
        "Supporting Information\npubs.acs.org/joc\nArticle\n"
        "Photoredox Coupling of Thiouracils\n"
        "Cite This: J. Org. Chem. 2026, 91, 1234–1242\n"))) return 107;
    // Real RSC supplementary covers frequently use this exact first line.
    if (!luna::FrontMatter::isSupplementCover(QStringLiteral(
        "Supplementary Information (SI) for Organic & Biomolecular Chemistry.\n"
        "Table of Contents\nMaterials and Methods\n"))) return 108;
    // Both single-line and two-line OBC mastheads are used in RSC PDFs.
    const QString obcCover = QStringLiteral(
        "Organic & Biomolecular Chemistry\nPAPER\n"
        "Photoredox Functionalization of N-Heterocycles\n"
        "through Radical C-C Bond Formation\n"
        "Jane Chemist, Alex Researcher\n"
        "DOI: 10.1039/D6OB00864F\n");
    if (luna::FrontMatter::rscTitle(obcCover) != QStringLiteral(
        "Photoredox Functionalization of N-Heterocycles through Radical C-C Bond Formation"))
        return 109;
    qInfo() << "[PASS] Local-only citation paste/format, override, move/restart, collision and PDF info";
    return 0;
}
