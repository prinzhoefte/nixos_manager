#pragma once

#include "CommandRunner.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace nixm {

/// One path reported by `git status`.
struct GitFileChange {
    QString path;             // repo-relative
    QString originalPath;     // set for renames
    QChar indexStatus = QLatin1Char('.');      // staged side
    QChar worktreeStatus = QLatin1Char('.');   // unstaged side
    bool untracked = false;
    bool ignored = false;
    bool conflicted = false;

    bool isStaged() const;
    bool isUnstaged() const;
    /// For a conflict: did our side / their side delete the file?
    bool deletedByUs() const;
    bool deletedByThem() const;
    /// "modified", "added", "deleted", "untracked", …
    QString describe() const;
};

struct GitCommit {
    QString hash;
    QString shortHash;
    QString author;
    QString date;
    QString subject;
    QString body;             // the message below the subject line
    int parentCount = 0;      // 0 for the root commit, 2+ for a merge
    QString refs;             // "HEAD -> main, origin/main", …

    bool isMerge() const { return parentCount > 1; }
};

/// One path touched by a commit.
struct GitCommitFile {
    QChar status;             // A, M, D, R, C, T
    QString path;             // the path after the commit
    QString oldPath;          // set for renames and copies
};

struct GitBranch {
    QString name;             // "main", "origin/feature"
    bool remote = false;
    bool current = false;
    QString upstream;         // local branches only
    QString subject;          // tip commit
    QString date;
};

struct GitStatus {
    bool isRepository = false;
    QString root;             // repository top level, may be above the config dir
    QString branch;
    QString upstream;
    QString remoteUrl;
    int ahead = 0;
    int behind = 0;
    bool detached = false;
    bool hasCommits = false;
    bool hasIdentity = false; // user.name and user.email are both set
    QVector<GitFileChange> changes;
    QString error;            // non-empty when git refused to answer
    /// An operation git has paused half-way, usually on a conflict:
    /// "merge", "revert", "cherry-pick" or "rebase". Empty otherwise.
    QString operation;

    int stagedCount() const;
    int unstagedCount() const;
    int conflictCount() const;
};

/// Version control for the configuration tree.
///
/// Read-only queries run synchronously and return parsed results; everything
/// that changes the repository is handed back as a CommandRunner::Step so it
/// goes through the same log pane and privilege handling as nixos-rebuild.
namespace GitRepo {

bool available();

GitStatus status(const QString &dir);
/// Unified diff for one path, or for everything when `path` is empty.
QString diff(const QString &dir, const QString &path, bool staged);
/// Newest first. With `path`, only the commits that touched that file,
/// following it across renames.
QVector<GitCommit> log(const QString &dir, int limit = 25, const QString &path = QString());
/// What one commit changed. A merge is compared with its first parent.
QVector<GitCommitFile> commitFiles(const QString &dir, const QString &hash);
/// The patch one commit introduced, optionally for a single path.
QString commitDiff(const QString &dir, const QString &hash, const QString &path = QString());
/// How the tree at `hash` differs from `to` (HEAD by default), optionally for
/// one path: "what has changed since then".
QString compareDiff(const QString &dir, const QString &hash, const QString &path = QString(),
    const QString &to = QStringLiteral("HEAD"));
/// True when the commit is already on a remote-tracking branch, so rewriting
/// it would make the local branch diverge from what others have.
bool isPushed(const QString &dir, const QString &hash);
/// Local branches first, then remote ones. Symbolic refs like origin/HEAD are
/// left out.
QVector<GitBranch> branches(const QString &dir);
/// True when every commit on `ref` is already in `into`, so deleting `ref`
/// loses nothing.
bool isMergedInto(const QString &dir, const QString &ref,
    const QString &into = QStringLiteral("HEAD"));
/// `git check-ref-format --branch`: would git accept this as a branch name?
bool isValidBranchName(const QString &dir, const QString &name);
/// Contents of `.gitignore` at the repository root, empty when there is none.
QString readGitignore(const QString &dir);

CommandRunner::Step init(const QString &dir);
CommandRunner::Step stage(const QString &dir, const QStringList &paths);
CommandRunner::Step unstage(const QString &dir, const QStringList &paths);
CommandRunner::Step commit(const QString &dir, const QString &message, bool amend);
CommandRunner::Step push(const QString &dir, const QString &branch, bool setUpstream);
/// Fast-forward only by default; with `allowMerge` a diverged branch is
/// merged with the remote, which can stop on conflicts.
CommandRunner::Step pull(const QString &dir, bool allowMerge = false);
CommandRunner::Step fetch(const QString &dir);
CommandRunner::Step discard(const QString &dir, const QStringList &paths);

// Branches
CommandRunner::Step switchBranch(const QString &dir, const QString &name, bool remote);
CommandRunner::Step createBranch(const QString &dir, const QString &name,
    const QString &startPoint, bool switchTo);
CommandRunner::Step deleteBranch(const QString &dir, const QString &name, bool force);
CommandRunner::Step merge(const QString &dir, const QString &branch);

// Undo
/// A new commit that cancels `hash`. Safe on pushed history.
CommandRunner::Step revert(const QString &dir, const GitCommit &commit);
/// `git reset --soft HEAD~1`: the commit goes, its changes stay staged.
CommandRunner::Step undoLastCommit(const QString &dir);
/// Writes the file as it was at `hash` into the working tree, unstaged.
CommandRunner::Step restoreFile(const QString &dir, const QString &hash, const QString &path);

// Conflicts
enum class ConflictSide { Mine, Theirs };
/// Resolves a conflicted path by taking one side whole. Handles the case
/// where the chosen side deleted the file. During a rebase git's "ours" is
/// the branch being rebased onto, so the sides are swapped to keep "mine"
/// meaning the user's own work.
QVector<CommandRunner::Step> resolveConflict(const QString &dir, const GitStatus &status,
    const GitFileChange &change, ConflictSide side);
CommandRunner::Step markResolved(const QString &dir, const QStringList &paths);
/// `git <operation> --abort`.
CommandRunner::Step abortOperation(const QString &dir, const QString &operation);
/// Finishes a paused operation once every conflict is resolved, keeping the
/// message git prepared.
CommandRunner::Step continueOperation(const QString &dir, const QString &operation);
/// Two commands: user.name and user.email, written to this repository only.
QVector<CommandRunner::Step> setIdentity(const QString &dir, const QString &name,
    const QString &email);
/// `git config --global --add safe.directory <dir>`, for the "dubious
/// ownership" refusal you get on a root-owned tree.
CommandRunner::Step markSafeDirectory(const QString &dir);

} // namespace GitRepo
} // namespace nixm
