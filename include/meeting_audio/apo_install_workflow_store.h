#pragma once

#include "meeting_audio/apo_install_workflow.h"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace meeting_audio {

struct ApoInstallWorkflowStoredEndpointJournal {
    std::filesystem::path path;
    ApoInstallJournal journal;
};

struct ApoInstallWorkflowJournalSet {
    std::filesystem::path pnpJournalPath;
    ApoPnpProvisionJournal pnpJournal;
    // Missing files are omitted so an interrupted setup can wait for the
    // selected endpoints whose journals have not yet been prepared.
    std::vector<ApoInstallWorkflowStoredEndpointJournal> endpointJournals;
};

struct ApoInstallWorkflowEndpointStoreBinding {
    std::wstring endpointGuid;
    ApoInstallJournalDeviceStore* deviceStore = nullptr;
};

// Creates exactly one final directory with a protected DACL granting full
// access to LocalSystem and Builtin Administrators. Its parent must already
// exist and be trusted. Existing directories are accepted only if their DACL
// exactly matches that policy; this function never repairs a broader ACL.
bool CreateOrVerifyApoInstallWorkflowStorageDirectory(
    const std::filesystem::path& directory,
    std::wstring* errorMessage = nullptr);

// Journal storage must already exist and be protected by its caller, normally
// an elevated installer using a machine-only ACL. These helpers never create
// directories or touch devices/system registry state.
bool BuildApoInstallWorkflowPnpJournalPath(
    const std::filesystem::path& storageDirectory,
    const std::wstring& transactionId,
    std::filesystem::path* path,
    std::wstring* errorMessage = nullptr);

bool BuildApoInstallWorkflowEndpointJournalPath(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    std::filesystem::path* path,
    std::wstring* errorMessage = nullptr);

// Creation functions refuse to overwrite an existing transaction. Resume by
// loading the journal set instead of rebuilding a write-ahead log.
bool SaveApoInstallWorkflowPnpJournal(
    const std::filesystem::path& storageDirectory,
    const ApoPnpProvisionJournal& journal,
    std::filesystem::path* savedPath,
    std::wstring* errorMessage = nullptr);

bool SaveApoInstallWorkflowEndpointJournal(
    const std::filesystem::path& storageDirectory,
    const ApoPnpProvisionJournal& pnpJournal,
    const ApoInstallJournal& endpointJournal,
    std::filesystem::path* savedPath,
    std::wstring* errorMessage = nullptr);

// Loads the parent journal and all endpoint journals whose GUID-derived paths
// exist. A missing endpoint journal is normal while setup is being prepared;
// a present but invalid or unrelated journal fails the entire load.
bool LoadApoInstallWorkflowJournalSet(
    const std::filesystem::path& storageDirectory,
    const std::wstring& transactionId,
    ApoInstallWorkflowJournalSet* journalSet,
    std::wstring* errorMessage = nullptr);

// Connects a loaded durable journal set to the existing single-step executor.
// A missing endpoint adapter is reported as Pending; no endpoint write occurs.
ApoInstallWorkflowResult ExecuteNextApoInstallWorkflowJournalSetStep(
    ApoInstallWorkflowJournalSet* journalSet,
    ApoPnpProvisionDeviceStore& pnpDeviceStore,
    std::span<const ApoInstallWorkflowEndpointStoreBinding> endpointDeviceStores);

}  // namespace meeting_audio
