#!/usr/bin/env python3
"""LUNA fixes for inline scripts and multi-page selection in pinned PDF4QT.

Only patches public MIT-licensed engine and widget code in the isolated
LUNA Windows build. No user PDF is read or modified. The existing PDF4QT
source must match the pinned upstream Git blob before any write.
"""
from __future__ import annotations
import argparse
import hashlib
from pathlib import Path
import sys

RELATIVE = Path("Pdf4QtLibCore/sources/pdftextlayout.cpp")
PINNED_BLOB_SHA1 = "a50aeb3ca241f41bd54c4d9d49bd5682f1bed2b8"
PINNED_LAYOUT_HEADER_SHA1 = "5a07185345fde9a4b2f90511a6736d5834a6486e"
LAYOUT_HEADER = RELATIVE.with_suffix(".h")
TOOL_SOURCE = Path("Pdf4QtLibWidgets/sources/pdfwidgettool.cpp")
TOOL_BLOB_SHA1 = "9afaf99909f662918c17621540eee0f9019aba65"
MARKER = "LUNA_SCRIPT_SELECTION_V1"

# Font ratio / horizontal adjacency / baseline displacement are deliberately
# bounded to avoid joining nearby columns, separate lines or large footnotes.
HELPER = r'''
// LUNA_SCRIPT_SELECTION_V1: superscript/subscript characters retain the
// reading order of their adjacent body word (C(sp3), CF3, ref. 23, affiliations).
// This changes only the text layout graph; glyphs, PDF bytes and drawing stay
// unchanged. Work in the already-rotated character coordinate system.
static bool isLunaInlineScript(const TextCharacter& a, const TextCharacter& b)
{
    if (a.character.isSpace() || b.character.isSpace() ||
        a.fontSize <= 0.0 || b.fontSize <= 0.0)
        return false;
    const TextCharacter& small = a.fontSize <= b.fontSize ? a : b;
    const TextCharacter& base = a.fontSize <= b.fontSize ? b : a;
    const qreal ratio = base.fontSize / small.fontSize;
    if (ratio < 1.10 || ratio > 2.5)
        return false;

    const QRectF smallBox = small.boundingBox.boundingRect();
    const QRectF baseBox = base.boundingBox.boundingRect();
    if (!smallBox.isValid() || !baseBox.isValid())
        return false;

    // Reject vertically stacked glyphs (adjacent lines, table cells or
    // equation rows) whose horizontal extents substantially coincide.
    // Inline scripts may overlap a base glyph's edge through kerning.
    const qreal overlap = qMax<qreal>(0.0,
        qMin(smallBox.right(), baseBox.right()) -
        qMax(smallBox.left(), baseBox.left()));
    if (overlap > smallBox.width() * 0.80 &&
        qAbs(small.position.x() - base.position.x()) < smallBox.width() * 0.35)
        return false;

    // A superscript must touch the base word horizontally, regardless of
    // whether it appears above or below the typographic baseline.
    const qreal gap = qMax<qreal>(0.0, qMax(
        smallBox.left() - baseBox.right(), baseBox.left() - smallBox.right()));
    if (gap > qMax<qreal>(1.5, base.fontSize * 0.24))
        return false;
    const qreal baselineOffset = qAbs(small.position.y() - base.position.y());
    // Treat near-body-sized glyphs as scripts only when tightly adjacent
    // and clearly displaced from the baseline, not as nearby line text.
    if (ratio < 1.20 && (gap > base.fontSize * 0.10 ||
        baselineOffset < base.fontSize * 0.20 ||
        baselineOffset > base.fontSize * 0.58))
        return false;
    if (baselineOffset < base.fontSize * 0.10 ||
        baselineOffset > base.fontSize * 0.72)
        return false;
    if (qAbs(smallBox.center().y() - baseBox.center().y()) >
        base.fontSize * 0.85)
        return false;
    return true;
}

// Some PDF text runs report advance smaller than their visible glyphs.
// Recover near-touching fragments of the same horizontal body line without
// connecting stacked lines or wider gaps between columns.
static bool isLunaAdjacentBodyRun(const TextCharacter& a, const TextCharacter& b)
{
    const qreal size = qMin(a.fontSize, b.fontSize);
    if (size <= 0.0 || qMax(a.fontSize, b.fontSize) > 1.15 * size ||
        qAbs(a.position.y() - b.position.y()) > 0.12 * size ||
        (a.angle > 2.0 && a.angle < 358.0))
        return false;
    const QRectF x = a.boundingBox.boundingRect(), y = b.boundingBox.boundingRect();
    if (!x.isValid() || !y.isValid() || qAbs(a.position.x() - b.position.x()) > 1.55 * size)
        return false;
    const qreal overlap = qMin(x.right(), y.right()) - qMax(x.left(), y.left());
    return overlap >= -0.48 * size && overlap <= 0.35 * qMin(x.width(), y.width());
}

// Detect a repeated, physically empty corridor before native neighbor edges
// can weld both columns into one line. Only consider substantial, aligned
// text runs on four consecutive body baselines. One wide justified gap,
// explicit word spaces, ragged single rows and rotated/RTL text are not
// evidence of a separate column.
struct LunaGutter { qreal x, loY, hiY, font; };
static std::vector<LunaGutter> findLunaLegacyGutters(const TextCharacters& characters, qreal angle)
{
    std::vector<LunaGutter> result;
    if ((angle > 2.0 && angle < 358.0) || characters.size() < 80 || characters.size() > 20000)
        return result;
    std::vector<const TextCharacter*> ordered;
    ordered.reserve(characters.size());
    for (const auto& g : characters)
    {
        if (g.character.direction() == QChar::DirR || g.character.direction() == QChar::DirAL)
            return result;
        if (g.fontSize >= 5.0 && g.boundingBox.boundingRect().isValid()) ordered.push_back(&g);
    }
    std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a->position.y() > b->position.y(); });
    struct Gap { qreal left, right, y, font, start, end; size_t row; };
    std::vector<Gap> gaps;
    size_t row = 0;
    for (size_t i=0; i<ordered.size();)
    {
        const auto *first=ordered[i];
        const qreal baseline=first->position.y(), size=first->fontSize;
        size_t j=i+1;
        while(j<ordered.size() && baseline-ordered[j]->position.y() <= .22*qMin(size,ordered[j]->fontSize)) ++j;
        std::vector<const TextCharacter*> glyphs;
        for(size_t k=i;k<j;++k)
            if (ordered[k]->fontSize >= .85*size && ordered[k]->fontSize <= 1.15*size)
                glyphs.push_back(ordered[k]);
        i=j;
        if(glyphs.size()<24) continue;
        ++row;
        std::sort(glyphs.begin(), glyphs.end(), [](auto a, auto b) {
            return a->boundingBox.boundingRect().left() < b->boundingBox.boundingRect().left();
        });
        const qreal start=glyphs.front()->boundingBox.boundingRect().left();
        qreal end=start;
        for(auto g:glyphs) end=qMax(end,g->boundingBox.boundingRect().right());
        qreal right=start;
        for(size_t k=0;k<glyphs.size();++k)
        {
            const auto *g=glyphs[k];
            const auto box=g->boundingBox.boundingRect();
            if(k>=12 && k+12<=glyphs.size() && !g->character.isSpace() &&
                !glyphs[k-1]->character.isSpace() &&
                right-start>=6*size && end-box.left()>=6*size &&
                box.left()-right >= .60*size && box.left()-right <= 1.6*size)
                gaps.push_back({right,box.left(),baseline,size,start,end,row});
            right=qMax(right,box.right());
        }
    }
    // Four neighboring rows must share a blank interval, not merely a
    // similar gap width. The right-hand run must start at the same x.
    for(size_t i=0;i<gaps.size();++i)
    {
        const auto& base=gaps[i];
        qreal lo=base.left, hi=base.right, lastY=base.y;
        size_t lastRow=base.row, count=1;
        for(size_t j=i+1;j<gaps.size();++j)
        {
            const auto& g=gaps[j];
            if(g.row==lastRow) continue;
            if(g.row>lastRow+1 || lastY-g.y>2.6*base.font) break;
            if(qAbs(g.font-base.font)>.15*base.font || qAbs(g.right-base.right)>.25*base.font ||
                qAbs(g.start-base.start)>.6*base.font ||
                qMin(hi,g.right)-qMax(lo,g.left)<.45*base.font) continue;
            lo=qMax(lo,g.left); hi=qMin(hi,g.right); lastY=g.y; lastRow=g.row; ++count;
        }
        if(count>=4)
        {
            result.push_back({(lo+hi)*.5,lastY-.25*base.font,base.y+.25*base.font,base.font});
        }
    }
    return result;
}
static std::vector<LunaGutter> findLunaNarrowGutters(const TextCharacters& characters, qreal angle)
{
    std::vector<LunaGutter> result = findLunaLegacyGutters(characters, angle);
    if ((angle > 2.0 && angle < 358.0) || characters.size() < 80 || characters.size() > 20000)
        return result;
    std::vector<const TextCharacter*> ordered;
    ordered.reserve(characters.size());
    for (const auto& g : characters)
    {
        if (g.character.direction() == QChar::DirR || g.character.direction() == QChar::DirAL)
            return result;
        if (g.fontSize >= 5.0 && g.boundingBox.boundingRect().isValid()) ordered.push_back(&g);
    }
    std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a->position.y() > b->position.y(); });
    struct Gap { qreal left, right, y, font, start, end; size_t row; };
    std::vector<Gap> gaps;
    size_t row = 0;
    for (size_t i=0; i<ordered.size();)
    {
        const auto *first=ordered[i];
        const qreal baseline=first->position.y(), size=first->fontSize;
        size_t j=i+1;
        while(j<ordered.size() && baseline-ordered[j]->position.y() <= .22*qMin(size,ordered[j]->fontSize)) ++j;
        std::vector<const TextCharacter*> glyphs;
        for(size_t k=i;k<j;++k)
            if (ordered[k]->fontSize >= .85*size && ordered[k]->fontSize <= 1.15*size)
                glyphs.push_back(ordered[k]);
        i=j;
        if(glyphs.size()<24) continue;
        ++row;
        std::sort(glyphs.begin(), glyphs.end(), [](auto a, auto b) {
            return a->boundingBox.boundingRect().left() < b->boundingBox.boundingRect().left();
        });
        const qreal start=glyphs.front()->boundingBox.boundingRect().left();
        qreal end=start;
        for(auto g:glyphs) end=qMax(end,g->boundingBox.boundingRect().right());
        qreal right=start;
        for(size_t k=0;k<glyphs.size();++k)
        {
            const auto *g=glyphs[k];
            const auto box=g->boundingBox.boundingRect();
            if(k>=12 && k+12<=glyphs.size() && !g->character.isSpace() &&
                right-start>=6*size && end-box.left()>=6*size &&
                box.left()-right >= .60*size)
                gaps.push_back({right,box.left(),baseline,size,start,end,row});
            right=qMax(right,box.right());
        }
    }
    // Four neighboring rows must share a blank interval, not merely a
    // similar gap width. The right-hand run must start at the same x.
    for(size_t i=0;i<gaps.size();++i)
    {
        const auto& base=gaps[i];
        // Start only in a plausible body gutter, then accept ragged endings
        // and indented starts when the same physical corridor remains empty.
        if (base.right-base.left > 3.5*base.font ||
            base.end-base.start < 36*base.font ||
            base.left-base.start < 12*base.font ||
            base.end-base.right < 12*base.font) continue;
        qreal lo=base.left, hi=base.right, lastY=base.y;
        size_t lastRow=base.row;
        std::vector<const Gap*> matched{&base};
        auto compatible = [&](const Gap& g) {
            return g.end-g.start>=36*g.font && qAbs(g.font-base.font)<=.15*base.font &&
                qAbs(g.right-base.right)<=2.5*base.font &&
                qAbs(g.start-base.start)<=2.5*base.font &&
                qMin(hi,g.right)-qMax(lo,g.left)>=.45*base.font;
        };
        for(size_t j=i+1;j<gaps.size();++j)
        {
            const auto& g=gaps[j];
            if(g.row==lastRow) continue;
            if(g.row>lastRow+(matched.size()>=8?3:2) || lastY-g.y>(matched.size()>=8?5.0:4.0)*base.font) break;
            if(!compatible(g)) continue;
            lo=qMax(lo,g.left); hi=qMin(hi,g.right); lastY=g.y; lastRow=g.row;
            matched.push_back(&g);
        }
        if(matched.size()<4) continue;
        lastY=base.y; lastRow=base.row;
        for(size_t j=i;j>0;)
        {
            const auto& g=gaps[--j];
            if(g.row==lastRow) continue;
            if(lastRow>g.row+(matched.size()>=8?3:2) || g.y-lastY>(matched.size()>=8?5.0:4.0)*base.font) break;
            if(!compatible(g)) continue;
            lo=qMax(lo,g.left); hi=qMin(hi,g.right); lastY=g.y; lastRow=g.row;
            matched.push_back(&g);
        }
        // Only mark rows that independently exhibit the physical gap.
        // Never split a full-width heading between two columns simply
        // because its baseline is inside a confirmed column band.
        for(const auto* g:matched)
            result.push_back({(lo+hi)*.5,g->y-.34*base.font,g->y+.34*base.font,base.font});
    }
    // Collapse repeated evidence from overlapping seed rows. Keep
    // distinct corridors (e.g. different columns), not O(rows^2) copies.
    std::sort(result.begin(),result.end(),[](const LunaGutter& a,const LunaGutter& b) {
        return std::tie(a.loY,a.x)<std::tie(b.loY,b.x);
    });
    std::vector<LunaGutter> unique;
    for(const auto& g:result)
    {
        if(!unique.empty() && qAbs(unique.back().loY-g.loY)<.05*g.font &&
           qAbs(unique.back().x-g.x)<.10*g.font) continue;
        unique.push_back(g);
    }
    return unique;
}
static bool crossesLunaGutter(const std::vector<LunaGutter>& gutters, qreal a, qreal b, qreal y)
{
    for(const auto& g:gutters)
        if(y>=g.loY && y<=g.hiY && qMin(a,b)<g.x && qMax(a,b)>g.x)
            return true;
    return false;
}

'''
INTRO = "/// Nearest character found by the spatial index of text characters\n"
BEFORE_LINE = r'''            if (info.squaredDistance < maximalDistance * maximalDistance && // 1)
                std::fabs(characters[i].position.y() - characters[info.index].position.y()) < fontSizeMin * m_settings.charactersOnLineSensitivity && // 2)
                fontSizeMax / fontSizeMin < m_settings.fontSensitivity) // 3)
'''
AFTER_LINE = r'''            if (crossesLunaGutter(narrowGutters, characters[i].position.x(), characters[info.index].position.x(),
                                  (characters[i].position.y()+characters[info.index].position.y())*.5)) continue;
            const bool nativeSameLine =
                info.squaredDistance < maximalDistance * maximalDistance &&
                std::fabs(characters[i].position.y() - characters[info.index].position.y()) <
                    fontSizeMin * m_settings.charactersOnLineSensitivity &&
                fontSizeMax / fontSizeMin < m_settings.fontSensitivity;
            // Adjacent raised/lowered glyphs may be a separate PDF text run.
            // Join them into the same logical line before sorting by X. This
            // preserves Ctrl+C order and the selection/highlighter geometry.
            const bool inlineScript = isLunaInlineScript(characters[i], characters[info.index]);
            if (inlineScript && !nativeSameLine)
            {
                const bool firstSmall = characters[i].fontSize < characters[info.index].fontSize;
                scriptEdges.push_back({firstSmall ? i : info.index, firstSmall ? info.index : i});
            }
            if (nativeSameLine || isLunaAdjacentBodyRun(characters[i], characters[info.index]))
'''
BEFORE_SCRIPT_SETUP = r'''    PDFUnionFindAlgorithm<size_t> textLinesUF(characterCount);
'''
AFTER_SCRIPT_SETUP = r'''    const auto narrowGutters = findLunaNarrowGutters(characters, angle);
    PDFUnionFindAlgorithm<size_t> textLinesUF(characterCount);
    // Attach raised/lowered components only after normal line edges are known.
    // A citation between two body baselines must never weld those two lines.
    struct ScriptEdge { size_t small; size_t base; };
    std::vector<ScriptEdge> scriptEdges;
'''
BEFORE_SCRIPT_ATTACH = r'''    std::map<size_t, TextCharacters> lineToCharactersMap;
'''
AFTER_SCRIPT_ATTACH = r'''    struct ScriptBest { qreal distance; qreal y; qreal font; };
    std::map<size_t, ScriptBest> bestScriptBaseline;
    std::vector<size_t> scriptRoots;
    scriptRoots.reserve(scriptEdges.size());
    std::map<size_t, qreal> nativeComponentFont;
    for (size_t i = 0; i < characterCount; ++i)
    {
        const size_t root = textLinesUF.find(i);
        nativeComponentFont[root] = qMax(nativeComponentFont[root], characters[i].fontSize);
    }
    for (const auto& edge : scriptEdges)
    {
        const size_t root = textLinesUF.find(edge.small);
        scriptRoots.push_back(root);
        const auto& small = characters[edge.small];
        const auto& base = characters[edge.base];
        if (nativeComponentFont[root] > 1.10 * small.fontSize ||
            root == textLinesUF.find(edge.base)) continue;
        const qreal distance = qAbs(small.position.y() - base.position.y());
        const auto best = bestScriptBaseline.find(root);
        if (best == bestScriptBaseline.end() || distance < best->second.distance)
            bestScriptBaseline[root] = {distance, base.position.y(), base.fontSize};
    }
    for (size_t i = 0; i < scriptEdges.size(); ++i)
    {
        const auto& edge = scriptEdges[i];
        const auto chosen = bestScriptBaseline.find(scriptRoots[i]);
        if (chosen == bestScriptBaseline.end()) continue;
        const auto& best = chosen->second;
        if (nativeComponentFont[scriptRoots[i]] > 1.10 * characters[edge.small].fontSize) continue;
        // Require the same body baseline on both sides of a script.
        if (qAbs(characters[edge.base].position.y() - best.y) <= 0.10 * best.font)
            textLinesUF.unify(edge.small, edge.base);
    }
    std::map<size_t, TextCharacters> lineToCharactersMap;
'''
BEFORE_ROW_FRAGMENTS = r'''    PDFTextLines lines;
    lines.reserve(lineToCharactersMap.size());
'''
AFTER_ROW_FRAGMENTS = r'''    // A wide justified space after a citation can leave two components
    // on the same body baseline. Join only if two nearby regular body
    // rows independently cross this gap, rather than a persistent gutter.
    if (lineToCharactersMap.size() <= 600)
    {
        struct Fragment { size_t root; qreal left, right, baseline, font; };
        std::vector<Fragment> fragments;
        for (const auto& item : lineToCharactersMap)
        {
            qreal largest = 0;
            for (const auto& g : item.second)
                if (!g.character.isSpace()) largest = qMax(largest, g.fontSize);
            if (largest <= 0) continue;
            std::vector<qreal> baselines;
            qreal left = std::numeric_limits<qreal>::infinity(), right = -left;
            for (const auto& g : item.second)
            {
                if (g.character.isSpace()) continue;
                const auto b = g.boundingBox.boundingRect();
                left = qMin(left, b.left()); right = qMax(right, b.right());
                if (g.fontSize >= .90 * largest) baselines.push_back(g.position.y());
            }
            if (baselines.empty() || right <= left) continue;
            std::sort(baselines.begin(), baselines.end());
            fragments.push_back({item.first, left, right, baselines[baselines.size()/2], largest});
        }
        bool joined = false;
        for (size_t i = 0; i < fragments.size(); ++i)
            for (size_t j = i+1; j < fragments.size(); ++j)
            {
                const auto& x = fragments[i]; const auto& y = fragments[j];
                const qreal font = qMin(x.font,y.font);
                if (font <= 0 || qMax(x.font,y.font) > 1.15 * font ||
                    qAbs(x.baseline-y.baseline) > .10*font) continue;
                const qreal a = qMin(x.right,y.right), b = qMax(x.left,y.left);
                if (b < a || b-a > .90*font) continue;
                const qreal base = (x.baseline+y.baseline)*.5;
                if (crossesLunaGutter(narrowGutters, x.left, y.left, base)) continue;
                // A neighboring line must span and extend well beyond
                // both edges. The two supports must be distinct rows.
                std::vector<qreal> support;
                for (const auto& z : fragments)
                {
                    const qreal dy = qAbs(z.baseline-base);
                    if (dy < .65*font || dy > 2.60*font ||
                        z.font < .9*font || z.font > 1.15*font ||
                        z.left > a-1.5*font || z.right < b+1.5*font) continue;
                    if (std::none_of(support.begin(),support.end(),[&](qreal prev) {
                            return qAbs(prev-z.baseline) < .30*font; }))
                        support.push_back(z.baseline);
                    if (support.size() >= 2) break;
                }
                if (support.size() >= 2)
                {
                    textLinesUF.unify(x.root,y.root);
                    joined = true;
                }
            }
        if (joined)
        {
            lineToCharactersMap.clear();
            for (size_t i = 0; i < characterCount; ++i)
                lineToCharactersMap[textLinesUF.find(i)].push_back(characters[i]);
        }
    }

    PDFTextLines lines;
    lines.reserve(lineToCharactersMap.size());
'''
BEFORE_SPACE = r'''                    if (!previousCharacter.character.isSpace() && QLineF(previousCharacter.position, currentCharacter.position).length() > previousCharacter.advance * 1.2)
'''
AFTER_SPACE = r'''                    if (!previousCharacter.character.isSpace() &&
                        !isLunaInlineScript(previousCharacter, currentCharacter) &&
                        !(isLunaAdjacentBodyRun(previousCharacter, currentCharacter) &&
                          currentCharacter.boundingBox.boundingRect().left() -
                            previousCharacter.boundingBox.boundingRect().right() <=
                            0.18 * qMin(previousCharacter.fontSize, currentCharacter.fontSize)) &&
                        QLineF(previousCharacter.position, currentCharacter.position).length() >
                            previousCharacter.advance * 1.2)
'''

BEFORE_HORIZONTAL_BLOCK = r'''        if (blockBoundingRect.intersects(rect))
        {
            bool isTopPointAboveText = false;
'''
AFTER_HORIZONTAL_BLOCK = r'''        // QRectF does not intersect a zero-height rectangle. A horizontal
        // mouse drag still crosses text, but a click must remain unselected.
        const bool horizontalDragHitsBlock = xMin < xMax && yMin == yMax &&
            yMin >= blockBoundingRect.top() && yMin <= blockBoundingRect.bottom() &&
            xMin < blockBoundingRect.right() && xMax > blockBoundingRect.left();
        if (blockBoundingRect.intersects(rect) || horizontalDragHitsBlock)
        {
            bool isTopPointAboveText = false;
'''
BEFORE_HORIZONTAL_ORDER = r'''            if (itLineA == itLineB && itLineA != lines.cend())
'''
AFTER_HORIZONTAL_ORDER = r'''            if (horizontalDragHitsBlock || (itLineA == itLineB && itLineA != lines.cend()))
'''

BEFORE_COLUMN_ORDER = r'''    std::map<size_t, PDFTextLines> blockToLines;
'''
AFTER_COLUMN_ORDER = r'''    // Keep clear two-column body text in document order even when a
    // full-width heading bridges the two columns in native block grouping.
    // Apply before numbering blocks so drawing and clipboard agree.
    if ((angle <= 2.0 || angle >= 358.0) && lineCount >= 4 && lineCount <= 400)
    {
        std::vector<qreal> starts;
        bool ltr = true;
        for (size_t i = 0; i < lineCount; ++i)
        {
            starts.push_back(lineBoundingRects[i].left());
            for (const auto& glyph : lines[i].getCharacters())
            {
                const auto direction = glyph.character.direction();
                if (direction == QChar::DirR || direction == QChar::DirAL) ltr = false;
            }
        }
        std::sort(starts.begin(), starts.end());
        std::vector<size_t> chosen[4];
        qreal bestGap = 0;
        bool ambiguous = false;
        for (size_t split = 1; ltr && split < starts.size(); ++split)
        {
            const qreal gap = starts[split] - starts[split - 1];
            if (gap < 28) continue;
            const qreal rightEdgeOfGutter = starts[split];
            std::vector<size_t> groups[4];
            QRectF body[2];
            for (size_t i = 0; i < lineCount; ++i)
            {
                const QRectF& box = lineBoundingRects[i];
                const int side = box.left() >= rightEdgeOfGutter ? 1 :
                    (box.right() <= rightEdgeOfGutter - 4 ? 0 : -1);
                if (side < 0) continue;
                groups[side + 1].push_back(i);
                body[side] = body[side].united(box);
            }
            if (groups[1].size() < 2 || groups[2].size() < 2 ||
                qMin(body[0].bottom(), body[1].bottom()) -
                    qMax(body[0].top(), body[1].top()) < 8) continue;
            const QRectF combined = body[0].united(body[1]);
            bool spansBody = false;
            for (size_t i = 0; i < lineCount; ++i)
            {
                const QRectF& box = lineBoundingRects[i];
                if (box.left() >= rightEdgeOfGutter || box.right() <= rightEdgeOfGutter - 4)
                    continue;
                if (box.center().y() > combined.bottom()) groups[0].push_back(i);
                else if (box.center().y() < combined.top()) groups[3].push_back(i);
                else { spansBody = true; break; }
            }
            if (spansBody) continue;
            if (bestGap > 0) ambiguous = true;
            if (gap > bestGap)
            {
                bestGap = gap;
                for (int j = 0; j < 4; ++j) chosen[j] = std::move(groups[j]);
            }
        }
        if (bestGap > 0 && !ambiguous)
        {
            const QTransform inverse = angleMatrix.inverted();
            for (auto& group : chosen)
            {
                std::stable_sort(group.begin(), group.end(), [&](size_t a, size_t b) {
                    const auto& x = lineBoundingRects[a];
                    const auto& y = lineBoundingRects[b];
                    return std::make_pair(-qRound(x.center().y() * 100), x.left()) <
                           std::make_pair(-qRound(y.center().y() * 100), y.left());
                });
                size_t previous = lineCount;
                PDFTextLines segment;
                auto flush = [&]() {
                    if (segment.empty()) return;
                    PDFTextBlock block(qMove(segment));
                    block.applyTransform(inverse);
                    m_blocks.emplace_back(qMove(block));
                    segment.clear();
                };
                for (size_t index : group)
                {
                    const size_t originalBlock = textBlocksUF.find(index);
                    if (originalBlock != previous) flush();
                    segment.push_back(qMove(lines[index]));
                    previous = originalBlock;
                }
                flush();
            }
            return;
        }
    }

    std::map<size_t, PDFTextLines> blockToLines;
'''

BEFORE_READING_RANGE = r'''PDFTextSelection PDFTextLayout::createTextSelection(PDFInteger pageIndex, const QPointF& point1, const QPointF& point2, QColor selectionColor, bool strictSelection)
{
    PDFTextSelection selection;
'''
AFTER_READING_RANGE = r'''// Map each mouse position to a caret in the existing logical line order.
// A rectangular marquee cuts off the bottom of column one and the top of
// column two. Select a contiguous reading range instead of intersecting a box.
static bool selectLunaReadingRange(const PDFTextBlocks& blocks, PDFInteger page,
                                  QPointF a, QPointF b, QColor color,
                                  PDFTextSelection& selection)
{
    struct Hit
    {
        PDFCharacterPointer caret;
        QRectF lineBox;
        qreal horizontalMiss = 0.0;
        qreal distance = std::numeric_limits<qreal>::infinity();
        bool supported = false;
    };
    auto locate = [&](QPointF point, const QRectF* lane = nullptr)
    {
        Hit hit;
        const PDFTextLine* selectedLine = nullptr;
        for (size_t bi = 0; bi < blocks.size(); ++bi)
        {
            const auto& lines = blocks[bi].getLines();
            for (size_t li = 0; li < lines.size(); ++li)
            {
                const auto& line = lines[li];
                if (line.getCharacters().empty()) continue;
                const QRectF box = line.getBoundingBox().boundingRect();
                // When the other endpoint is in empty space underneath a
                // short column, stay in its text lane. Do not use headings
                // or adjacent columns as substitute endpoints.
                if (lane && (box.left() < lane->left() - 4.0 ||
                             box.right() > lane->right() + 4.0 ||
                             box.right() <= lane->left() || box.left() >= lane->right()))
                    continue;
                const qreal dx = point.x() - qBound(box.left(), point.x(), box.right());
                const qreal dy = point.y() - qBound(box.top(), point.y(), box.bottom());
                // Prefer the nearest line, breaking overlapping-box ties
                // by its center. Then snap horizontally, even on scripts.
                const qreal distance = dx * dx + dy * dy +
                    0.04 * qPow(point.y() - box.center().y(), 2);
                if (distance >= hit.distance) continue;
                hit.distance = distance;
                hit.lineBox = box;
                hit.horizontalMiss = qAbs(dx);
                hit.caret = { page, bi, li, 0 };
                selectedLine = &line;
            }
        }
        if (!selectedLine) return hit;
        const auto& glyphs = selectedLine->getCharacters();
        const qreal angle = glyphs.front().angle;
        hit.supported = (angle <= 2.0 || angle >= 358.0) &&
            std::none_of(glyphs.begin(), glyphs.end(), [](const TextCharacter& glyph) {
                const auto d = glyph.character.direction();
                return d == QChar::DirR || d == QChar::DirAL;
            });
        if (lane && point.y() < hit.lineBox.top()) {
            hit.caret.characterIndex = glyphs.size();
            return hit;
        }
        if (lane && point.y() > hit.lineBox.bottom())
            return hit;
        for (const auto& glyph : glyphs)
        {
            if (point.x() <= glyph.boundingBox.boundingRect().center().x()) break;
            ++hit.caret.characterIndex;
        }
        return hit;
    };

    if (a == b) return true;
    Hit start = locate(a), end = locate(b);
    if (!start.supported || !end.supported) return false;
    // An endpoint over real text may switch columns. A nearest-line guess
    // across a gutter must not steal an endpoint still within the other
    // endpoint's column footprint. Apply symmetrically for reverse drags.
    auto keepLane = [&](const Hit& anchor, const Hit& focus, QPointF point)
    {
        if (anchor.horizontalMiss > 1.0 || focus.horizontalMiss < 4.0)
            return focus;
        const QRectF lane = blocks[anchor.caret.blockIndex].getBoundingBox().boundingRect();
        if (point.x() < lane.left() || point.x() > lane.right())
            return focus;
        const Hit local = locate(point, &lane);
        return local.supported ? local : focus;
    };
    const Hit correctedStart = keepLane(end, start, a);
    end = keepLane(start, end, b);
    start = correctedStart;
    // A horizontal drag wholly in white space between lines is not text.
    if (a.y() == b.y() && start.caret.blockIndex == end.caret.blockIndex &&
        start.caret.lineIndex == end.caret.lineIndex &&
        (a.y() < start.lineBox.top() || a.y() > start.lineBox.bottom()))
        return true;
    if (end.caret < start.caret) std::swap(start, end);

    PDFTextSelectionItems ranges;
    for (size_t bi = start.caret.blockIndex; bi <= end.caret.blockIndex; ++bi)
    {
        const auto& lines = blocks[bi].getLines();
        PDFCharacterPointer first, last;
        const size_t firstLine = bi == start.caret.blockIndex ? start.caret.lineIndex : 0;
        const size_t lastLine = bi == end.caret.blockIndex ? end.caret.lineIndex + 1 : lines.size();
        for (size_t li = firstLine; li < lastLine; ++li)
        {
            const auto& chars = lines[li].getCharacters();
            if (chars.empty()) continue;
            const size_t from = bi == start.caret.blockIndex && li == start.caret.lineIndex
                ? start.caret.characterIndex : 0;
            const size_t to = bi == end.caret.blockIndex && li == end.caret.lineIndex
                ? end.caret.characterIndex : chars.size();
            if (from >= to) continue;
            if (!first.isValid()) first = { page, bi, li, from };
            last = { page, bi, li, to - 1 };
        }
        if (first.isValid()) ranges.emplace_back(first, last);
    }
    selection.addItems(ranges, color);
    selection.build();
    return true;
}

PDFTextSelection PDFTextLayout::createTextSelection(PDFInteger pageIndex, const QPointF& point1, const QPointF& point2, QColor selectionColor, bool strictSelection)
{
    PDFTextSelection selection;

    if (!strictSelection && selectLunaReadingRange(m_blocks, pageIndex, point1, point2,
                                                 selectionColor, selection))
        return selection;
'''
BEFORE_COPY_RANGE = r'''    auto it = std::find(m_characterPointers.cbegin(), m_characterPointers.cend(), begin);
    auto itEnd = std::find(m_characterPointers.cbegin(), m_characterPointers.cend(), end);
'''
AFTER_COPY_RANGE = r'''    const auto first = m_characterPointers.cbegin();
    const auto pastLast = m_characterPointers.cend();
    auto it = std::find(first, pastLast, begin);
    auto itEnd = std::find(first, pastLast, end);
    // A removed soft hyphen can be a range endpoint. Do not accidentally
    // extend the selection to the rest of the page or return an empty copy.
    if (it == pastLast)
        it = std::find_if(first, pastLast, [&](const PDFCharacterPointer& p) {
            return p.isValid() && !(p < begin) && !(end < p);
        });
    if (itEnd == pastLast)
    {
        const auto candidate = std::find_if(m_characterPointers.crbegin(), m_characterPointers.crend(),
            [&](const PDFCharacterPointer& p) { return p.isValid() && !(end < p) && !(p < begin); });
        if (candidate != m_characterPointers.crend()) itEnd = std::prev(candidate.base());
    }
    if (it == pastLast || itEnd == pastLast) return QString();
'''

# Source-order fallback is applied only after the previous independently verified geometry patch.
SOURCE_ORDER_PATCHES = (
    ('        (a.y() < start.lineBox.top() || a.y() > start.lineBox.bottom()))\n        return true;\n    if (end.caret < start.caret) std::swap(start, end);\n\n',
     '        (a.y() < start.lineBox.top() || a.y() > start.lineBox.bottom()))\n        return true;\n\n    auto sourceCross=[&]() -> bool {\n        if(start.horizontalMiss>1.0 || end.horizontalMiss>1.0 ||\n           !start.lineBox.adjusted(-1,-1,1,1).contains(a) || !end.lineBox.adjusted(-1,-1,1,1).contains(b))return false;\n        Hit lhs=start,rhs=end;\n        if(lhs.lineBox.left()>rhs.lineBox.left())std::swap(lhs,rhs);\n        if(lhs.lineBox.right()+2>rhs.lineBox.left())return false;\n        const auto& leftLine=blocks[lhs.caret.blockIndex].getLines()[lhs.caret.lineIndex];\n        const auto& rightLine=blocks[rhs.caret.blockIndex].getLines()[rhs.caret.lineIndex];\n        const qreal font=qMin(leftLine.getCharacters().front().fontSize,rightLine.getCharacters().front().fontSize);\n        if(font<=0 || lhs.lineBox.width()<2.5*font || rhs.lineBox.width()<2.5*font)return false;\n        const quint32 first=leftLine.getSourceOrdinal(),last=rightLine.getSourceOrdinal();\n        if(first>=last || last==std::numeric_limits<quint32>::max())return false;\n        qreal gutter=0;\n        struct LocalLine{quint32 ordinal;size_t bi,li;QRectF box;};\n        std::vector<LocalLine> ordered;\n        size_t scannedLines=0;\n        for(size_t bi=0;bi<blocks.size();++bi){\n            const auto& ls=blocks[bi].getLines();\n            scannedLines+=ls.size();\n            if(scannedLines>600)return false;\n            for(size_t li=0;li<ls.size();++li){\n                const auto& line=ls[li];const auto box=line.getBoundingBox().boundingRect();\n                const auto angle=line.getAngle();\n                if(angle>2.0 && angle<358.0)continue;\n                const quint32 n=line.getSourceOrdinal();\n                if(n>=first && n<=last){\n                    if(std::any_of(line.getCharacters().begin(),line.getCharacters().end(),[](const auto& ch){auto d=ch.character.direction();return d==QChar::DirR||d==QChar::DirAL;}))return false;\n                    ordered.push_back({n,bi,li,box});\n                }\n            }\n        }\n        if(ordered.size()<2 || ordered.size()>300)return false;\n        std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.ordinal<b.ordinal;});\n        if(ordered.front().bi!=lhs.caret.blockIndex || ordered.front().li!=lhs.caret.lineIndex ||\n           ordered.back().bi!=rhs.caret.blockIndex || ordered.back().li!=rhs.caret.lineIndex)return false;\n        // The actual left ending may be short and the right start indented.\n        // Find a common physically blank separator for the entire source\n        // interval, not a midpoint guessed from just two endpoint boxes.\n        qreal bestGap=2.0;\n        std::vector<qreal> prefix(ordered.size()),suffix(ordered.size());\n        for(size_t i=0;i<ordered.size();++i)prefix[i]=i?qMax(prefix[i-1],ordered[i].box.right()):ordered[i].box.right();\n        for(size_t i=ordered.size();i--;)suffix[i]=i+1<ordered.size()?qMin(suffix[i+1],ordered[i].box.left()):ordered[i].box.left();\n        for(size_t i=1;i<ordered.size();++i){\n            if(suffix[i]-prefix[i-1]>bestGap){\n                bestGap=suffix[i]-prefix[i-1];gutter=(prefix[i-1]+suffix[i])*.5;\n            }\n        }\n        if(bestGap<=2.0)return false;\n        // Establish actual two-column body lanes independently of short\n        // endpoint rows. At least two separate paired body baselines must\n        // exist, not merely disjoint fragments of one paragraph or table.\n        std::vector<QRectF> leftBody,rightBody;\n        for(const auto& block:blocks)\n            for(const auto& line:block.getLines()){\n                const auto box=line.getBoundingBox().boundingRect();\n                if(box.width()<8*font)continue;\n                if(box.right()<=gutter)leftBody.push_back(box);\n                else if(box.left()>=gutter)rightBody.push_back(box);\n            }\n        std::vector<qreal> paired;\n        for(const auto& box:leftBody){\n            if(std::any_of(rightBody.begin(),rightBody.end(),[&](const QRectF& r){return qAbs(r.center().y()-box.center().y())<1.6*font;}) &&\n                std::none_of(paired.begin(),paired.end(),[&](qreal y){return qAbs(y-box.center().y())<.7*font;}))\n                paired.push_back(box.center().y());\n            if(paired.size()>=2)break;\n        }\n        if(paired.size()<2)return false;\n        bool right=false;int previousSide=-1;qreal lastY=0;\n        PDFTextSelectionItems ranges;\n        for(const auto& e:ordered){\n            const int side=e.box.right()<=gutter?0:(e.box.left()>=gutter?1:-1);\n            if(side<0 || (right&&side==0))return false;\n            if(previousSide==side && (e.box.center().y()>lastY+.65*font || lastY-e.box.center().y()>4*font))return false;\n            if(side==1)right=true;\n            previousSide=side;lastY=e.box.center().y();\n            const auto& chars=blocks[e.bi].getLines()[e.li].getCharacters();\n            size_t begin=e.ordinal==first?lhs.caret.characterIndex:0;\n            size_t end=e.ordinal==last?rhs.caret.characterIndex:chars.size();\n            if(begin<end)ranges.emplace_back(PDFCharacterPointer{page,e.bi,e.li,begin},PDFCharacterPointer{page,e.bi,e.li,end-1});\n        }\n        if(!right||ranges.empty())return false;\n        selection.addSourceOrderedItems(ranges,color);selection.build();return true;\n    };\n    if(sourceCross())return true;\n    if (end.caret < start.caret) std::swap(start, end);\n\n'),
    ('        {\n            const PDFTextFlow& textFlow = flows.front();\n            for (auto it = itBegin; it != itEnd; ++it)\n            {\n                text << textFlow.getText(it->start, it->end);\n            }\n        }\n',
     '        {\n            const PDFTextFlow& textFlow = flows.front();\n            const bool ordered=std::all_of(itBegin,itEnd,[](const auto& item){\n                return item.copyOrdinal!=std::numeric_limits<quint32>::max();\n            });\n            if(ordered)\n            {\n                std::vector<PDFTextSelection::iterator> ranges;\n                for(auto it=itBegin;it!=itEnd;++it)ranges.push_back(it);\n                std::stable_sort(ranges.begin(),ranges.end(),[](auto a,auto b){return a->copyOrdinal<b->copyOrdinal;});\n                for(auto it:ranges)text << textFlow.getText(it->start,it->end);\n            }\n            else\n            {\n                for(auto it=itBegin;it!=itEnd;++it)text << textFlow.getText(it->start,it->end);\n            }\n        }\n'),
    ('    const size_t characterCount = characters.size();\n    PDFTextCharacterSpatialIndex spatialIndex(characters, 16);\n    {\n        TextCharacters orderedCharacters;\n',
     '    const size_t characterCount = characters.size();\n    PDFTextCharacterSpatialIndex spatialIndex(characters, 16);\n    std::vector<size_t> sourceOrdinal;\n    sourceOrdinal.reserve(characterCount);\n    {\n        TextCharacters orderedCharacters;\n'),
    ('        {\n            orderedCharacters.push_back(characters[index]);\n        }\n        characters = qMove(orderedCharacters);\n',
     '        {\n            orderedCharacters.push_back(characters[index]);\n            sourceOrdinal.push_back(index);\n        }\n        characters = qMove(orderedCharacters);\n'),
    ('    }\n\n    PDFTextLines lines;\n    lines.reserve(lineToCharactersMap.size());\n',
     '    }\n\n    std::map<size_t,size_t> lineOrdinal;\n    for(size_t i=0;i<characterCount;++i){\n        const auto root=textLinesUF.find(i);\n        auto ins=lineOrdinal.emplace(root,sourceOrdinal[i]);\n        if(!ins.second)ins.first->second=qMin(ins.first->second,sourceOrdinal[i]);\n    }\n    PDFTextLines lines;\n    lines.reserve(lineToCharactersMap.size());\n'),
    ('    {\n        lines.emplace_back(qMove(item.second));\n    }\n\n',
     '    {\n        lines.emplace_back(qMove(item.second));\n        lines.back().setSourceOrdinal(quint32(lineOrdinal.at(item.first)));\n    }\n\n'),
    ('    {\n        quint32 characterCount = 0;\n        float angle = 0.0f;\n        float boundingBox[8] = { };\n',
     '    {\n        quint32 characterCount = 0;\n        quint32 sourceOrdinal = std::numeric_limits<quint32>::max();\n        float angle = 0.0f;\n        float boundingBox[8] = { };\n'),
    ('QByteArray PDFTextLayoutStorageHelper::pack(const PDFTextLayout& layout)\n{\n    static_assert(sizeof(Header) == 32 && sizeof(Block) == 44 && sizeof(Line) == 48 && sizeof(Shape) == 36 && sizeof(Character) == 12, "Compact text layout must not have a padding.");\n\n    const PDFTextBlocks& textBlocks = layout.getTextBlocks();\n',
     'QByteArray PDFTextLayoutStorageHelper::pack(const PDFTextLayout& layout)\n{\n    static_assert(sizeof(Header) == 32 && sizeof(Block) == 44 && sizeof(Line) == 52 && sizeof(Shape) == 36 && sizeof(Character) == 12, "Compact text layout must not have a padding.");\n\n    const PDFTextBlocks& textBlocks = layout.getTextBlocks();\n'),
    ('            line.characterCount = quint32(textLine.getCharacters().size());\n            line.angle = packNumber(textLine.getAngle());\n            packBoundingBox(textLine.getBoundingBox(), origin, line.boundingBox);\n            packPoint(textLine.getTopLeft(), origin, line.topLeft);\n',
     '            line.characterCount = quint32(textLine.getCharacters().size());\n            line.angle = packNumber(textLine.getAngle());\n            line.sourceOrdinal = textLine.getSourceOrdinal();\n            packBoundingBox(textLine.getBoundingBox(), origin, line.boundingBox);\n            packPoint(textLine.getTopLeft(), origin, line.topLeft);\n'),
    ('\n            textLines.emplace_back(qMove(textCharacters), unpackBoundingBox(line.boundingBox, origin), unpackPoint(line.topLeft, origin));\n        }\n\n',
     '\n            textLines.emplace_back(qMove(textCharacters), unpackBoundingBox(line.boundingBox, origin), unpackPoint(line.topLeft, origin));\n            textLines.back().setSourceOrdinal(line.sourceOrdinal);\n        }\n\n'),
    ('{\n    std::transform(items.cbegin(), items.cend(), std::back_inserter(m_items), [color] (const auto& item) { return PDFTextSelectionColoredItem(item.first, item.second, color); });\n}\n\n',
     '{\n    std::transform(items.cbegin(), items.cend(), std::back_inserter(m_items), [color] (const auto& item) { return PDFTextSelectionColoredItem(item.first, item.second, color); });\n}\n\nvoid PDFTextSelection::addSourceOrderedItems(const PDFTextSelectionItems& items, QColor color)\n{\n    quint32 ordinal=0;\n    for(const auto& item:items){\n        m_items.emplace_back(item.first,item.second,color);\n        m_items.back().copyOrdinal=ordinal++;\n    }\n}\n\n'),
)

SOURCE_ORDER_HEADER_PATCHES = (
    ('\n#include <set>\n#include <list>\n#include <array>\n#include <compare>\n\nnamespace pdf\n{\nclass PDFGlyphOutline;\nclass PDFTextLayout;\n',
     '\n#include <set>\n#include <list>\n#include <array>\n#include <compare>\n#include <limits>\n\nnamespace pdf\n{\nclass PDFGlyphOutline;\nclass PDFTextLayout;\n'),
    ('    explicit PDFTextLine(TextCharacters characters, const PDFTextBoundingBox& boundingBox, const QPointF& topLeft);\n\n    const TextCharacters& getCharacters() const { return m_characters; }\n    const PDFTextBoundingBox& getBoundingBox() const { return m_boundingBox; }\n    const QPointF& getTopLeft() const { return m_topLeft; }\n\n    /// Get angle inclination of block\n    PDFReal getAngle() const;\n\n    void applyTransform(const QTransform& matrix);\n\nprivate:\n    TextCharacters m_characters;\n    PDFTextBoundingBox m_boundingBox;\n    QPointF m_topLeft;\n};\n\nusing PDFTextLines = std::vector<PDFTextLine>;\n',
     '    explicit PDFTextLine(TextCharacters characters, const PDFTextBoundingBox& boundingBox, const QPointF& topLeft);\n\n    const TextCharacters& getCharacters() const { return m_characters; }\n    const PDFTextBoundingBox& getBoundingBox() const { return m_boundingBox; }\n    const QPointF& getTopLeft() const { return m_topLeft; }\n    quint32 getSourceOrdinal() const { return m_sourceOrdinal; }\n    void setSourceOrdinal(quint32 ordinal) { m_sourceOrdinal=ordinal; }\n\n    /// Get angle inclination of block\n    PDFReal getAngle() const;\n\n    void applyTransform(const QTransform& matrix);\n\nprivate:\n    TextCharacters m_characters;\n    quint32 m_sourceOrdinal = std::numeric_limits<quint32>::max();\n    PDFTextBoundingBox m_boundingBox;\n    QPointF m_topLeft;\n};\n\nusing PDFTextLines = std::vector<PDFTextLine>;\n'),
    ('    inline bool operator<(const PDFTextSelectionColoredItem& other) const { return std::tie(start, end) < std::tie(other.start, other.end); }\n\n    PDFCharacterPointer start;\n    PDFCharacterPointer end;\n    QColor color;\n};\nusing PDFTextSelectionColoredItems = std::vector<PDFTextSelectionColoredItem>;\n\n/// Text selection, can be used across multiple pages. Also defines color\n/// for each text selection.\n',
     '    inline bool operator<(const PDFTextSelectionColoredItem& other) const { return std::tie(start, end) < std::tie(other.start, other.end); }\n\n    PDFCharacterPointer start;\n    PDFCharacterPointer end;\n    QColor color;\n    quint32 copyOrdinal = std::numeric_limits<quint32>::max();\n};\nusing PDFTextSelectionColoredItems = std::vector<PDFTextSelectionColoredItem>;\n\n/// Text selection, can be used across multiple pages. Also defines color\n/// for each text selection.\n'),
    ("\n    /// Adds text selection items to selection\n    /// \\param items Items\n    /// \\param color Color for items (must include alpha channel)\n    void addItems(const PDFTextSelectionItems& items, QColor color);\n\n    /// Builds text selection, so it is prepared for rendering. Text selection,\n    /// which is not build, can't be used for rendering.\n    void build();\n\n",
     "\n    /// Adds text selection items to selection\n    /// \\param items Items\n    /// \\param color Color for items (must include alpha channel)\n    void addItems(const PDFTextSelectionItems& items, QColor color);\n    void addSourceOrderedItems(const PDFTextSelectionItems& items, QColor color);\n\n    /// Builds text selection, so it is prepared for rendering. Text selection,\n    /// which is not build, can't be used for rendering.\n    void build();\n\n"),
)

TOOL_ANCHOR = "void PDFSelectTextTool::mouseReleaseEvent(QWidget* widget, QMouseEvent* event)\n"
PAGE_RANGE_HELPER = r'''// A drag across pages has two page-local endpoints. Build the same per-block
// ranges used by Select All, trimming only the first and last pages.
static PDFCharacterPointer findDragEndpoint(const PDFTextBlocks& blocks, PDFInteger pageIndex, QPointF target)
{
    PDFCharacterPointer best;
    qreal bestDistance = std::numeric_limits<qreal>::infinity();
    for (size_t blockIndex = 0; blockIndex < blocks.size(); ++blockIndex)
    {
        const auto& lines = blocks[blockIndex].getLines();
        for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex)
        {
            const auto& characters = lines[lineIndex].getCharacters();
            for (size_t characterIndex = 0; characterIndex < characters.size(); ++characterIndex)
            {
                const QPointF delta = characters[characterIndex].boundingBox.boundingRect().center() - target;
                const qreal distance = QPointF::dotProduct(delta, delta);
                if (distance < bestDistance)
                {
                    bestDistance = distance;
                    best = { pageIndex, blockIndex, lineIndex, characterIndex };
                }
            }
        }
    }
    return best;
}

static PDFTextSelection selectDragAcrossPages(PDFAsynchronousTextLayoutCompiler* compiler,
                                              PDFInteger firstPage, QPointF firstPoint,
                                              PDFInteger lastPage, QPointF lastPoint)
{
    if (firstPage > lastPage)
    {
        std::swap(firstPage, lastPage);
        std::swap(firstPoint, lastPoint);
    }

    PDFTextSelection selection;
    PDFTextSelectionItems ranges;
    for (PDFInteger page = firstPage; page <= lastPage; ++page)
    {
        const PDFTextLayout layout = compiler->getTextLayoutLazy(page);
        const auto& blocks = layout.getTextBlocks();
        const auto start = page == firstPage ? findDragEndpoint(blocks, page, firstPoint) : PDFCharacterPointer();
        const auto end = page == lastPage ? findDragEndpoint(blocks, page, lastPoint) : PDFCharacterPointer();
        const size_t firstBlock = start.isValid() ? start.blockIndex : 0;
        const size_t pastLastBlock = end.isValid() ? end.blockIndex + 1 : blocks.size();
        for (size_t block = firstBlock; block < pastLastBlock; ++block)
        {
            const auto& lines = blocks[block].getLines();
            if (lines.empty() || lines.front().getCharacters().empty() || lines.back().getCharacters().empty())
                continue;
            const PDFCharacterPointer blockStart{ page, block, 0, 0 };
            const PDFCharacterPointer blockEnd{ page, block, lines.size() - 1, lines.back().getCharacters().size() - 1 };
            ranges.emplace_back(start.isValid() && block == start.blockIndex ? start : blockStart,
                                end.isValid() && block == end.blockIndex ? end : blockEnd);
        }
    }
    selection.addItems(ranges, Qt::yellow);
    selection.build();
    return selection;
}

'''

def replace_one(source: str, before: str, after: str) -> str:
    if source.count(before) != 1:
        raise ValueError("Pinned PDFTextLayout semantic anchor missing or ambiguous")
    return source.replace(before, after, 1)

def patch_bytes(original: bytes) -> bytes:
    line_ending = b"\r\n" if b"\r\n" in original else b"\n"
    normalized = original.replace(b"\r\n", b"\n")
    git_blob = b"blob " + str(len(normalized)).encode("ascii") + b"\x00" + normalized
    if hashlib.sha1(git_blob).hexdigest() != PINNED_BLOB_SHA1:
        raise ValueError("Pinned PDF4QT text layout blob SHA mismatch")
    source = normalized.decode("utf-8")
    if MARKER in source:
        raise ValueError("Script selection patch is already present")
    source = replace_one(source, INTRO, HELPER + INTRO)
    source = replace_one(source, BEFORE_SCRIPT_SETUP, AFTER_SCRIPT_SETUP)
    source = replace_one(source, BEFORE_LINE, AFTER_LINE)
    source = replace_one(source, BEFORE_SCRIPT_ATTACH, AFTER_SCRIPT_ATTACH)
    source = replace_one(source, BEFORE_ROW_FRAGMENTS, AFTER_ROW_FRAGMENTS)
    source = replace_one(source, BEFORE_SPACE, AFTER_SPACE)
    source = replace_one(source, BEFORE_HORIZONTAL_BLOCK, AFTER_HORIZONTAL_BLOCK)
    source = replace_one(source, BEFORE_HORIZONTAL_ORDER, AFTER_HORIZONTAL_ORDER)
    source = replace_one(source, BEFORE_COLUMN_ORDER, AFTER_COLUMN_ORDER)
    source = replace_one(source, BEFORE_READING_RANGE, AFTER_READING_RANGE)
    source = replace_one(source, BEFORE_COPY_RANGE, AFTER_COPY_RANGE)
    for before, after in SOURCE_ORDER_PATCHES:
        source = replace_one(source, before, after)
    return source.encode("utf-8").replace(b"\n", line_ending)

def patch_layout_header_bytes(original: bytes) -> bytes:
    ending = b"\r\n" if b"\r\n" in original else b"\n"
    normalized = original.replace(b"\r\n", b"\n")
    blob = b"blob " + str(len(normalized)).encode("ascii") + b"\x00" + normalized
    if hashlib.sha1(blob).hexdigest() != PINNED_LAYOUT_HEADER_SHA1:
        raise ValueError("Pinned PDF4QT text layout header blob SHA mismatch")
    source = normalized.decode("utf-8")
    for before, after in SOURCE_ORDER_HEADER_PATCHES:
        source = replace_one(source, before, after)
    return source.encode("utf-8").replace(b"\n", ending)


def patch_tool_bytes(original: bytes) -> bytes:
    line_ending = b"\r\n" if b"\r\n" in original else b"\n"
    normalized = original.replace(b"\r\n", b"\n")
    git_blob = b"blob " + str(len(normalized)).encode("ascii") + b"\x00" + normalized
    if hashlib.sha1(git_blob).hexdigest() != TOOL_BLOB_SHA1:
        raise ValueError("Pinned PDF4QT text selection tool blob SHA mismatch")
    source = normalized.decode("utf-8")
    source = replace_one(source, "#include <algorithm>\n", "#include <algorithm>\n#include <limits>\n")
    source = replace_one(source, TOOL_ANCHOR, PAGE_RANGE_HELPER + TOOL_ANCHOR)
    release_start = source.index(TOOL_ANCHOR)
    move_start = source.index("void PDFSelectTextTool::mouseMoveEvent", release_start)
    move_end = source.index("void PDFSelectTextTool::setActiveImpl", move_start)
    release = source[release_start:move_start]
    move = source[move_start:move_end]
    release = replace_one(release, """            else
            {
                setSelection(pdf::PDFTextSelection());
            }
""", """            else if (pageIndex >= 0)
            {
                setSelection(selectDragAcrossPages(getProxy()->getTextLayoutCompiler(),
                    m_selectionInfo.pageIndex, m_selectionInfo.selectionStartPoint, pageIndex, pagePoint));
            }
""")
    move = replace_one(move, """        else
        {
            setSelection(pdf::PDFTextSelection());
        }
""", """        else if (pageIndex >= 0)
        {
            setSelection(selectDragAcrossPages(getProxy()->getTextLayoutCompiler(),
                m_selectionInfo.pageIndex, m_selectionInfo.selectionStartPoint, pageIndex, pagePoint));
        }
""")
    source = source[:release_start] + release + move + source[move_end:]
    return source.encode("utf-8").replace(b"\n", line_ending)


def patch_clip_generator(original: bytes, *, header: bool) -> bytes:
    """Track actual graphics-state clipping in the selectable text collector."""
    ending = b"\r\n" if b"\r\n" in original else b"\n"
    normalized = original.replace(b"\r\n", b"\n")
    blob = b"blob " + str(len(normalized)).encode("ascii") + b"\x00" + normalized
    expected = (
        "d68148823652409ab70ac1f8df9ea2edaef53ed6" if header else
        "48040c4ec69104ed85940e886ba5d68555874b8a"
    )
    if hashlib.sha1(blob).hexdigest() != expected:
        raise ValueError("Pinned PDF4QT clipping collector blob SHA mismatch")
    source = normalized.decode("utf-8")
    if header:
        source = replace_one(source, '\nnamespace pdf\n{\n', '''
#include <QPainterPath>
#include <optional>
#include <vector>

namespace pdf
{
''')
        source = replace_one(source, '    PDFTextLayout m_textLayout;', '''    void performClipping(const QPainterPath& path, Qt::FillRule rule) override;
    void performSaveGraphicState(ProcessOrder order) override;
    void performRestoreGraphicState(ProcessOrder order) override;
    // Null means unrestricted. An engaged empty path means nothing remains visible.
    std::optional<QPainterPath> m_selectionClip;
    std::vector<std::optional<QPainterPath>> m_selectionClipStack;
    PDFTextLayout m_textLayout;''')
    else:
        source = replace_one(source, '#include "pdftextlayoutgenerator.h"\n', '#include "pdftextlayoutgenerator.h"\n#include "pdffont.h"\n')
        source = replace_one(source,
            'void PDFTextLayoutGenerator::performOutputCharacter(const PDFTextCharacterInfo& info)\n',
            '''void PDFTextLayoutGenerator::performClipping(const QPainterPath& path, Qt::FillRule rule)
{
    // Store the clip in exactly the device coordinate space of info.matrix.
    QPainterPath deviceClip = getCurrentWorldMatrix().map(path);
    deviceClip.setFillRule(rule);
    if (m_selectionClip) m_selectionClip = m_selectionClip->intersected(deviceClip);
    else m_selectionClip = deviceClip;
}

void PDFTextLayoutGenerator::performSaveGraphicState(ProcessOrder order)
{
    if (order == ProcessOrder::AfterOperation) m_selectionClipStack.push_back(m_selectionClip);
}

void PDFTextLayoutGenerator::performRestoreGraphicState(ProcessOrder order)
{
    if (order == ProcessOrder::BeforeOperation && !m_selectionClipStack.empty())
    {
        m_selectionClip = m_selectionClipStack.back();
        m_selectionClipStack.pop_back();
    }
}

void PDFTextLayoutGenerator::performOutputCharacter(const PDFTextCharacterInfo& info)
''')
        source = replace_one(source, '        m_textLayout.addCharacter(info);', '''        if (m_selectionClip)
        {
            if (m_selectionClip->isEmpty()) return;
            if (info.outline && info.outline->getBoundingRect().isValid())
            {
                const QRectF box = info.matrix.mapRect(info.outline->getBoundingRect()).normalized();
                if (!m_selectionClip->boundingRect().intersects(box) ||
                    !m_selectionClip->intersects(box)) return;
            }
            else if (!m_selectionClip->contains(info.matrix.map(QPointF(0, 0)))) return;
        }
        m_textLayout.addCharacter(info);''')
    return source.encode("utf-8").replace(b"\n", ending)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("pdf4qt_root", type=Path)
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    root = args.pdf4qt_root.resolve(strict=True)
    outputs = {}
    generator = RELATIVE.with_name("pdftextlayoutgenerator.cpp")
    for relative, patch in (
        (RELATIVE, patch_bytes),
        (LAYOUT_HEADER, patch_layout_header_bytes),
        (TOOL_SOURCE, patch_tool_bytes),
        (generator, lambda original: patch_clip_generator(original, header=False)),
        (generator.with_suffix(".h"), lambda original: patch_clip_generator(original, header=True)),
    ):
        path = root / relative
        if not path.is_file() or path.is_symlink():
            raise ValueError("Expected ordinary pinned PDF4QT text selection file")
        outputs[path] = patch(path.read_bytes())
    if not args.dry_run:
        for path, output in outputs.items():
            path.write_bytes(output)
    print("[PASS] LUNA inline-script and multi-page selection patches",
          "(verified only)" if args.dry_run else "(applied)")

if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as e:
        print("[BLOCK]", e, file=sys.stderr)
        sys.exit(1)
