#pragma once

#include "CommandRunner.h"

#include <QString>
#include <QVector>

namespace nixm {

/// One entry of the NixOS system profile.
struct Generation {
    int number = 0;
    QString date;
    QString nixosVersion;
    QString kernel;
    bool current = false;
};

/// Builds the command sequences for every system-level action the UI offers.
/// Nothing here runs anything by itself; the caller hands the steps to a
/// CommandRunner, which keeps privilege handling and logging in one place.
namespace SystemOps {

constexpr const char *kSystemProfile = "/nix/var/nix/profiles/system";

enum class RebuildAction { Switch, Boot, Test, DryBuild, DryActivate, Build };

QString rebuildActionName(RebuildAction a);
QVector<RebuildAction> allRebuildActions();
/// True when the action changes the running or booted system.
bool rebuildNeedsRoot(RebuildAction a);

/// Where a rebuild is built and activated. Empty means this machine.
struct RemoteTarget {
    QString targetHost;          ///< `--target-host`, e.g. "root@server"
    QString buildHost;           ///< `--build-host`
    bool useRemoteSudo = false;  ///< `--use-remote-sudo` on the target
};

/// `nixos-rebuild <action> --flake <root>#<host>` (or without --flake for a
/// plain /etc/nixos tree). With a target host the activation happens over SSH,
/// so nothing runs as root locally.
CommandRunner::Step rebuild(RebuildAction action, const QString &root, const QString &host,
    bool isFlake, const QStringList &extraArgs = {}, const RemoteTarget &remote = {});

/// The store path of a system generation's profile link.
QString generationPath(int generation);
constexpr const char *kCurrentSystem = "/run/current-system";

/// What changes between two system closures: package versions added, removed
/// and upgraded. Uses `nvd` when installed, `nix store diff-closures` otherwise.
CommandRunner::Step diffClosures(const QString &from, const QString &to);

/// Builds `host` without activating it, into `outDir`/result, then compares
/// the result with the running system.
QVector<CommandRunner::Step> previewRebuild(const QString &root, const QString &host,
    bool isFlake, const QStringList &extraArgs, const QString &outDir);

/// Evaluates every host and runs statix, deadnix and `nixfmt --check` over
/// `nixFiles`. A linter that is not installed runs through `nix run nixpkgs#…`.
/// Every step continues on error, since findings are reported by exit code.
QVector<CommandRunner::Step> checkConfiguration(const QString &root, bool isFlake,
    const QVector<QPair<QString, QString>> &hosts, const QStringList &nixFiles);

/// One finding from checkConfiguration's output.
struct CheckIssue {
    enum Severity { Error, Warning, Style };
    Severity severity = Warning;
    QString tool;        ///< "eval", "statix", "deadnix", "nixfmt"
    QString file;        ///< absolute path inside `root`, or empty
    int line = 0;        ///< 1-based, 0 when unknown
    int column = 0;
    QString message;
};
/// Parses the output of one check step. Store paths of the copied flake
/// source (`/nix/store/…-source/hosts/x.nix`) are mapped back into `root`.
QVector<CheckIssue> parseCheckOutput(const QString &tool, const QString &output,
    const QString &root);

/// Reads the system profile. Safe to call as a normal user.
///
/// The profile directory is read directly rather than shelling out to
/// `nix-env`, so this works with no `nix` on PATH, in any locale, and from a
/// desktop launcher with a minimal environment. `nix-env` is still tried as a
/// fallback for unusual layouts. When nothing is found, `diagnostic` explains
/// why instead of leaving the UI to guess.
QVector<Generation> listGenerations(QString *diagnostic = nullptr);

QVector<CommandRunner::Step> rollbackTo(int generation);
CommandRunner::Step deleteGenerations(const QVector<int> &generations);

/// Flake input handling.
CommandRunner::Step flakeUpdateAll(const QString &root, bool asRoot);
CommandRunner::Step flakeUpdateInput(const QString &root, const QString &input, bool asRoot);
/// Locked revisions from flake.lock / `nix flake metadata`, keyed by input name.
QHash<QString, QPair<QString, QString>> lockedInputs(const QString &root);

/// Cleanup, mirroring the usual `nix-collect-garbage -d` routine.
struct CleanupOptions {
    bool deleteSystemGenerations = true;
    int olderThanDays = 0;         ///< 0 means "all but the current generation"
    bool userProfiles = true;
    bool collectGarbage = true;
    bool optimiseStore = false;
    bool dryRun = false;
};
QVector<CommandRunner::Step> cleanup(const CleanupOptions &opts);

/// Best-effort disk usage of /nix/store, as a human readable string.
QString storeSize();

/// True when `nix` understands `nix flake update <input>` (Nix >= 2.19).
bool nixSupportsFlakeUpdateInput();

/// Installs a file with root privileges, used when the config tree is
/// root-owned and a plain write was refused.
CommandRunner::Step installFileAsRoot(const QString &tempPath, const QString &destination);

/// Removes a file or directory with root privileges, the counterpart of
/// installFileAsRoot for a root-owned tree. Refuses anything that is not a
/// nested path, so a mistake upstream cannot turn into `rm -rf /`; the caller
/// must treat a step with an empty `program` as "not possible".
CommandRunner::Step removePathAsRoot(const QString &path);

} // namespace SystemOps
} // namespace nixm
