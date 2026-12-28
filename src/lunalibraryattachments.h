// SPDX-License-Identifier: MIT
// Attachment methods included in the private LibraryPanel implementation.
    void arrangeManualSIRows(QListWidget* list) {
        if(!list)return;
        QHash<QString,QListWidgetItem*> items;
        for(int i=0;i<list->count();++i) {
            auto* row=list->item(i);
            row->setData(Qt::UserRole+10,false); // inline child
            row->setData(Qt::UserRole+11,0);     // parent SI count
            row->setData(Qt::UserRole+12,false); // parent expanded
            row->setData(Qt::UserRole+13,QString());
            row->setData(Qt::UserRole+14,false); // translation child
            row->setData(Qt::UserRole+15,0); // parent translation count
            items.insert(row->data(Qt::UserRole).toString().toCaseFolded(),row);
        }
        QHash<QListWidgetItem*,QList<QListWidgetItem*>> grouped;
        for(int i=0;i<list->count();++i) {
            auto* si=list->item(i);
            const QVariantMap info=si->data(Qt::UserRole+5).toMap();
            const bool linkedSI=info.value("manualSI").toBool();
            const QString parentName=info.value(linkedSI?"manualSiParentFile":"translationParentFile").toString();
            if(!luna::ManualSI::validParentFileName(parentName))continue;
            const QString siPath=si->data(Qt::UserRole).toString();
            const QString fullParent=QDir(QFileInfo(siPath).absolutePath())
                .filePath(parentName).toCaseFolded();
            auto* parent=items.value(fullParent,nullptr);
            if(!parent || parent==si)continue;
            const auto parentInfo=parent->data(Qt::UserRole+5).toMap();
            if(parentInfo.value("manualSI").toBool() ||
               !parentInfo.value("translationParentFile").toString().isEmpty())continue;
            si->setData(Qt::UserRole+14,!linkedSI);
            grouped[parent].append(si);
        }
        if(grouped.isEmpty())return;
        // Keep the top-level paper model intact: only physically associated
        // SI PDFs are re-ordered immediately beneath their manual parent.
        for(auto it=grouped.cbegin();it!=grouped.cend();++it) {
            auto* parent=it.key();
            const QString parentPath=parent->data(Qt::UserRole).toString();
            const bool expanded=expandedSIParents_.contains(parentPath);
            parent->setData(Qt::UserRole+11,it.value().size());
            parent->setData(Qt::UserRole+12,expanded);
            int translations=0;
            for(auto* child:it.value()) if(child->data(Qt::UserRole+14).toBool()) ++translations;
            parent->setData(Qt::UserRole+15,translations);
            int offset=0;
            for(auto* si:it.value()) {
                const int oldIndex=list->row(si);
                if(oldIndex<0)continue;
                auto* moved=list->takeItem(oldIndex);
                moved->setData(Qt::UserRole+10,true);
                moved->setData(Qt::UserRole+13,parentPath);
                list->insertItem(list->row(parent)+1+offset++,moved);
                moved->setHidden(!expanded && query_->text().isEmpty());
            }
        }
        QMetaObject::invokeMethod(list,"doItemsLayout",Qt::QueuedConnection);
    }
    void toggleManualSIGroup(const QString& parent) {
        if(expandedSIParents_.contains(parent))expandedSIParents_.remove(parent);
        else expandedSIParents_.insert(parent);
        for(auto* list:{folderPdfs_,allPdfs_,historyPdfs_}) {
            if(!list)continue;
            for(int i=0;i<list->count();++i) {
                auto* row=list->item(i);
                if(row->data(Qt::UserRole).toString()==parent &&
                   row->data(Qt::UserRole+11).toInt()>0)
                    row->setData(Qt::UserRole+12,expandedSIParents_.contains(parent));
                if(row->data(Qt::UserRole+10).toBool() &&
                   row->data(Qt::UserRole+13).toString()==parent)
                    row->setHidden(!expandedSIParents_.contains(parent) &&
                                  query_->text().isEmpty());
            }
            list->viewport()->update();
        }
    }
    bool changingTranslationLink_=false;
    bool changeTranslationParent(const QString& identity,const QString& name) {
        const QScopedValueRollback guard(changingTranslationLink_,true);
        return bibliography_.setTranslationParent(identity,name);
    }
    void addTranslationPdf(const QString& parent) {
        const QFileInfo paper(parent);
        if(!paper.isFile() || paper.isSymLink()) return;
        const QString picked=QFileDialog::getOpenFileName(this,
            QStringLiteral("번역본 PDF 선택"),paper.absolutePath(),QStringLiteral("PDF 파일 (*.pdf *.PDF)"));
        if(picked.isEmpty()) return;
        const QFileInfo input(picked);
        const QString source=input.canonicalFilePath();
        const auto warn=[this](const QString& message) {
            QMessageBox::warning(this,QStringLiteral("번역본 연결 실패"),message);
        };
        if(!input.isFile() || input.isSymLink() || source.isEmpty() ||
           !luna::ManualSI::validParentFileName(input.fileName()) ||
           source.compare(paper.canonicalFilePath(),Qt::CaseInsensitive)==0) {
            warn(QStringLiteral("원문과 다른 PDF 파일을 선택하세요."));
            return;
        }
        const QString sourceId=DocumentClaim::identity(source);
        const QVariantMap record=bibliography_.record(sourceId);
        const QString prior=record.value("translationParentFile").toString();
        const bool sameFolder=input.canonicalPath().compare(paper.canonicalPath(),Qt::CaseInsensitive)==0;
        if(record.value("manualSI").toBool() || (!prior.isEmpty() &&
           (!sameFolder || prior.compare(paper.fileName(),Qt::CaseInsensitive)!=0))) {
            warn(QStringLiteral("이미 다른 첨부로 연결된 PDF입니다. 먼저 기존 연결을 해제하세요."));
            return;
        }
        QString target=source;
        if(sameFolder) {
            QDirIterator siblings(paper.absolutePath(),QStringList{QStringLiteral("*.pdf"),QStringLiteral("*.PDF")},
                QDir::Files | QDir::NoSymLinks);
            while(siblings.hasNext()) {
                const auto child=bibliography_.record(DocumentClaim::identity(siblings.next()));
                if(child.value("translationParentFile").toString().compare(input.fileName(),Qt::CaseInsensitive)==0 ||
                   child.value("manualSiParentFile").toString().compare(input.fileName(),Qt::CaseInsensitive)==0) {
                    warn(QStringLiteral("다른 PDF가 이 파일에 연결되어 있으므로 번역본으로 붙일 수 없습니다."));
                    return;
                }
            }
        } else {
            for(auto* editor:window()->findChildren<pdfviewer::PDFEditorMainWindow*>()) {
                auto* controller=editor->getProgramController();
                if(!controller || !controller->getDocument() ||
                   DocumentClaim::identity(controller->getOriginalFileName())!=sourceId)continue;
                auto* undo=controller->findChild<pdfviewer::PDFUndoRedoManager*>();
                if(controller->getIsBusy() || !undo || !undo->isCurrentSaved()) {
                    warn(QStringLiteral("번역본의 변경을 저장한 뒤 다시 선택하세요."));
                    return;
                }
            }
            const QString stem=QStringLiteral("번역본 · ")+luna::ManualSI::safeTitle(input.completeBaseName());
            target.clear();
            for(int n=1;n<=999;++n) {
                const QString candidate=QDir(paper.absolutePath()).filePath(
                    stem+(n==1?QString():QStringLiteral(" (%1)").arg(n))+QStringLiteral(".pdf"));
                if(luna::ManualSI::targetIsClean(candidate)) { target=candidate; break; }
            }
            if(target.isEmpty() || !QFile::copy(source,target)) {
                warn(QStringLiteral("원문 폴더에 번역본을 복사할 수 없습니다. 기존 파일은 그대로입니다."));
                return;
            }
        }
        if(!changeTranslationParent(DocumentClaim::identity(target),paper.fileName())) {
            if(!sameFolder) QFile::remove(target); // Remove only the new import.
            warn(QStringLiteral("연결 정보를 저장할 수 없습니다. 원래 파일은 그대로입니다."));
            return;
        }
        expandedSIParents_.insert(parent);
        model_->refreshPdfCounts(root_);
        pages_->setCurrentIndex(0);
        selectFolder(paper.absolutePath());
    }
    void addManualSI(const QString& parent) {
        const QFileInfo paper(parent);
        if(!paper.isFile() || paper.isSymLink())return;
        const QString selected=QFileDialog::getOpenFileName(this,
            QStringLiteral("Supporting Information 추가 · PDF 선택"),
            paper.absolutePath(),QStringLiteral("PDF 파일 (*.pdf *.PDF)"));
        if(selected.isEmpty())return;
        const QString sourceIdentity=DocumentClaim::identity(selected);
        const QVariantMap existing=bibliography_.record(sourceIdentity);
        if(!existing.value("translationParentFile").toString().isEmpty()) {
            QMessageBox::warning(this,QStringLiteral("번역본 연결 유지"),
                QStringLiteral("이미 번역본으로 연결된 파일입니다. SI로 바꾸려면 먼저 연결을 해제하세요."));
            return;
        }
        if(existing.value("manualSI").toBool() &&
           existing.value("manualSiParentFile").toString().compare(
                paper.fileName(),Qt::CaseInsensitive)!=0) {
            QMessageBox::warning(this,QStringLiteral("SI 연결 충돌"),
                QStringLiteral("선택한 SI는 다른 원논문에 연결되어 있습니다. 먼저 기존 연결을 해제해 주세요."));
            return;
        }
        // Renaming the selected PDF currently open in the native editor
        // could invalidate its document/annotation controller. Never do it.
        const QString title=bibliography_.record(DocumentClaim::identity(parent))
            .value("title",paper.completeBaseName()).toString();
        const QFileInfo selectedInfo(selected);
        const bool sameFolder=selectedInfo.canonicalPath().compare(
            paper.canonicalPath(),Qt::CaseInsensitive)==0;
        const bool renameNeeded=sameFolder &&
            !luna::ManualSI::alreadyNamed(selectedInfo.fileName(),title);
        const QString opened=viewer_->getProgramController()->getOriginalFileName();
        if(renameNeeded && !opened.isEmpty() &&
           QFileInfo(opened).canonicalFilePath()==selectedInfo.canonicalFilePath()) {
            QMessageBox::information(this,QStringLiteral("열린 SI PDF"),
                QStringLiteral("현재 열린 SI PDF를 닫은 후 추가해 주세요. 주석과 저장 내용을 보존합니다."));
            return;
        }
        const auto placed=luna::ManualSI::placeNextToParent(selected,parent,title);
        if(!placed.success) {
            QMessageBox::warning(this,QStringLiteral("SI 추가 실패"),placed.error);
            return;
        }
        if(placed.renamedExisting) {
            QString error;
            if(!luna::reconcileExplorerRename(placed.previousPath,placed.path,bibliography_,&error)) {
                // Attempt the exact reverse rename + metadata reconciliation.
                // If this fails, do not delete either user's PDF or sidecar.
                QString rollback;
                if(luna::renameWithoutReplacement(placed.path,placed.previousPath)) {
                    if(!luna::reconcileExplorerRename(
                           placed.path,placed.previousPath,bibliography_,&rollback))
                        rollback=QStringLiteral("이전 이름의 메타데이터를 자동 복구하지 못했습니다.");
                } else rollback=QStringLiteral("이전 파일명으로 되돌리지 못했습니다.");
                QMessageBox::warning(this,QStringLiteral("SI 이름 변경 취소"),
                    QStringLiteral("SI PDF와 기존 주석·서지정보 연결을 확인할 수 없습니다.\\n%1\\n%2")
                        .arg(error,rollback));
                return;
            }
        }
        const QString siId=DocumentClaim::identity(placed.path);
        if(!bibliography_.attachManualSI(siId,paper.fileName())) {
            // Deleting an existing SI is never allowed. For an imported SI,
            // only the newly copied PDF can be removed on failed attachment.
            if(!placed.reusedExisting && !placed.renamedExisting)QFile::remove(placed.path);
            QMessageBox::warning(this,QStringLiteral("SI 연결 실패"),
                QStringLiteral("기존 SI와 서지정보는 보존했습니다. 다시 연결해 주세요."));
            return;
        }
        QString syncError;
        if(localSync_ && !localSync_->publish(placed.path,&syncError))
            QMessageBox::warning(this,QStringLiteral("SI 동기화 확인 필요"),
                QStringLiteral("로컬 SI 연결은 완료됐지만 MYBOX 메타데이터 저장을 확인하세요.\\n")+syncError);
        expandedSIParents_.insert(parent);
        model_->refreshPdfCounts(root_);
        pages_->setCurrentIndex(0);
        selectFolder(paper.absolutePath());
    }
    void detachManualSI(const QString& path) {
        if(!bibliography_.detachManualSI(DocumentClaim::identity(path)))return;
        if(localSync_)localSync_->publish(path);
        refreshFileLists();
    }

