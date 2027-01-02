#pragma once
#include <juce_core/juce_core.h>
#include <span>

namespace aion {
// Shared post-publication cleanup for overwrite backups. A replaced read-only
// destination inherits its read-only attribute when staged as a backup, so it
// is cleared only after publication commits (rollback restores the previous
// file unchanged). Any still-undeletable backup is named for the caller.
inline bool cleanupStagedBackups(std::span<juce::File> backups,std::span<char> backedUp,
                                 bool injectFailure,juce::String& failures){
    if(backups.size()!=backedUp.size())return false;
    bool all=true,injected=false;
    for(std::size_t i=0;i<backups.size();++i){
        if(!backedUp[i])continue;
        bool removed=false;
        if(injectFailure&&!injected){
            injected=true;
        }else if(!backups[i].exists()){
            removed=true;
        }else{
            (void)backups[i].setReadOnly(false);
            removed=backups[i].deleteFile()||!backups[i].exists();
        }
        if(removed){
            backedUp[i]=0;
        }else{
            all=false;
            if(failures.isNotEmpty())failures+=", ";
            failures+=backups[i].getFileName();
        }
    }
    return all;
}
// Transactional single-file replacement shared by WAV export, project archive
// and single-file user settings publication. An existing destination is staged
// as a unique sibling backup before the completed temporary is published; this
// lets an authorized overwrite replace a read-only destination on Windows
// (ReplaceFile refuses it) and restores the previous file unchanged when
// publication fails. Any backup surviving post-publication cleanup is reported
// by file name.
inline bool publishSingleFileWithBackup(juce::TemporaryFile& temporary,const juce::File& target,
                                        bool injectBackupCleanupFailure,bool injectPublishFailure,
                                        juce::String& cleanupFailures){
    cleanupFailures.clear();
    if(target.getFileName().isEmpty()||target.isDirectory())return false;
    if(!temporary.getFile().existsAsFile())return false;
    juce::File backup;
    bool backedUp=false,published=false;
    const auto restore=[&]{
        if(published){
            (void)target.setReadOnly(false);
            (void)target.deleteFile();
            published=false;
        }
        if(backedUp&&backup.moveFileTo(target))backedUp=false;
    };
    try {
        if(target.existsAsFile()){
            backup=target.getSiblingFile(target.getFileName()+".aion-backup-"+juce::Uuid().toString());
            if(!target.moveFileTo(backup))return false;
            backedUp=true;
        }else if(target.exists()){
            return false;
        }
        if(injectPublishFailure||!temporary.overwriteTargetFileWithTemporary()){
            restore();
            return false;
        }
        published=true;
    }catch(...){
        restore();
        throw;
    }
    if(!backedUp)return true;
    juce::File backupList[1]{backup};
    char backedUpFlags[1]{1};
    try {
        if(!cleanupStagedBackups(std::span<juce::File>(backupList,1),
                std::span<char>(backedUpFlags,1),injectBackupCleanupFailure,cleanupFailures)
            &&cleanupFailures.isEmpty())
            cleanupFailures="backup cleanup state is inconsistent";
    }catch(...){
        cleanupFailures=backup.getFileName();
    }
    return true;
}
}
