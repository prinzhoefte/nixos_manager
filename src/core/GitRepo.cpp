#include "GitRepo.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTextStream>

namespace nixm {
namespace {

CommandRunner::Step gitStep(const QString &dir, const QString &label, const QStringList &args)
{
    CommandRunner::Step s;
    s.label = label;
    s.program = QStringLiteral("git");
    s.args = args;
    s.workDir = dir;
    s.privilege = CommandRunner::AsUser;
    return s;
}

QString runGit(const QString &dir, const QStringList &args, int *exitCode = nullptr,
    int timeoutMs = 20000)
{
    return CommandRunner::captureOutput(QStringLiteral("git"), args, dir, timeoutMs, exitCode);
}

/// porcelain=v2 quotes paths containing unusual characters, C-style.
QString unquotePath(const QString &raw)
{
    if (!raw.startsWith(QLatin1Char('"')) || !raw.endsWith(QLatin1Char('"')) || raw.size() < 2)
        return raw;
    QString out;
    const QString inner = raw.mid(1, raw.size() - 2);
    for (int i = 0; i < inner.size(); ++i) {
        if (inner[i] == QLatin1Char('\\') && i + 1 < inner.size()) {
            const QChar next = inner[++i];
            if (next == QLatin1Char('n'))
                out += QLatin1Char('\n');
            else if (next == QLatin1Char('t'))
                out += QLatin1Char('\t');
            else
                out += next;
        } else {
            out += inner[i];
        }
    }
    return out;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────

bool GitFileChange::isStaged() const
{
    return !untracked && !conflicted && indexStatus != QLatin1Char('.')
        && indexStatus != QLatin1Char(' ');
}

bool GitFileChange::isUnstaged() const
{
    return untracked || conflicted
        || (worktreeStatus != QLatin1Char('.') && worktreeStatus != QLatin1Char(' '));
}

bool GitFileChange::deletedByUs() const
{
    return conflicted && indexStatus == QLatin1Char('D');
}

bool GitFileChange::deletedByThem() const
{
    return conflicted && worktreeStatus == QLatin1Char('D');
}

QString GitFileChange::describe() const
{
    if (conflicted) {
        if (indexStatus == QLatin1Char('D') && worktreeStatus == QLatin1Char('D'))
            return QObject::tr("conflict: deleted on both sides");
        if (deletedByUs())
            return QObject::tr("conflict: deleted here");
        if (deletedByThem())
            return QObject::tr("conflict: deleted there");
        if (indexStatus == QLatin1Char('A') && worktreeStatus == QLatin1Char('A'))
            return QObject::tr("conflict: added on both sides");
        return QObject::tr("conflict");
    }
    if (untracked)
        return QObject::tr("untracked");

    auto word = [](QChar c) -> QString {
        switch (c.toLatin1()) {
        case 'M':
            return QObject::tr("modified");
        case 'A':
            return QObject::tr("added");
        case 'D':
            return QObject::tr("deleted");
        case 'R':
            return QObject::tr("renamed");
        case 'C':
            return QObject::tr("copied");
        case 'T':
            return QObject::tr("type changed");
        default:
            return QString();
        }
    };

    const QString staged = word(indexStatus);
    const QString unstaged = word(worktreeStatus);
    if (!staged.isEmpty() && !unstaged.isEmpty() && staged != unstaged)
        return QObject::tr("%1, %2 unstaged").arg(staged, unstaged);
    if (!staged.isEmpty())
        return staged;
    if (!unstaged.isEmpty())
        return unstaged;
    return QObject::tr("changed");
}

int GitStatus::stagedCount() const
{
    int n = 0;
    for (const GitFileChange &c : changes)
        if (c.isStaged())
            ++n;
    return n;
}

int GitStatus::conflictCount() const
{
    int n = 0;
    for (const GitFileChange &c : changes)
        if (c.conflicted)
            ++n;
    return n;
}

int GitStatus::unstagedCount() const
{
    int n = 0;
    for (const GitFileChange &c : changes)
        if (c.isUnstaged())
            ++n;
    return n;
}

// ─────────────────────────────────────────────────────────────────────────────

namespace GitRepo {

bool available()
{
    static const bool found
        = !QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty();
    return found;
}

GitStatus status(const QString &dir)
{
    GitStatus out;
    if (!available()) {
        out.error = QObject::tr("git is not installed.");
        return out;
    }
    if (dir.isEmpty() || !QFileInfo::exists(dir))
        return out;

    int exitCode = 0;
    const QString topLevel
        = runGit(dir, { QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel") },
            &exitCode)
              .trimmed();

    if (exitCode != 0) {
        // "dubious ownership" is the common one on a root-owned /etc/nixos.
        if (topLevel.contains(QLatin1String("dubious ownership"))
            || topLevel.contains(QLatin1String("safe.directory")))
            out.error = topLevel.trimmed();
        return out;   // not a repository, which is a normal state
    }

    out.isRepository = true;
    out.root = topLevel;

    const QString name
        = runGit(dir, { QStringLiteral("config"), QStringLiteral("user.name") }).trimmed();
    const QString email
        = runGit(dir, { QStringLiteral("config"), QStringLiteral("user.email") }).trimmed();
    out.hasIdentity = !name.isEmpty() && !email.isEmpty();

    int remoteExit = 0;
    const QString remote = runGit(dir,
        { QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin") },
        &remoteExit)
                               .trimmed();
    if (remoteExit == 0)
        out.remoteUrl = remote;

    int headExit = 0;
    runGit(dir, { QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("HEAD") },
        &headExit);
    out.hasCommits = headExit == 0;

    const QString raw = runGit(dir,
        { QStringLiteral("status"), QStringLiteral("--porcelain=v2"), QStringLiteral("--branch"),
            QStringLiteral("--untracked-files=all") },
        &exitCode, 30000);
    if (exitCode != 0) {
        out.error = raw.trimmed();
        return out;
    }

    const auto lines = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("# branch.head "))) {
            out.branch = line.mid(14).trimmed();
            out.detached = out.branch == QLatin1String("(detached)");
        } else if (line.startsWith(QLatin1String("# branch.upstream "))) {
            out.upstream = line.mid(18).trimmed();
        } else if (line.startsWith(QLatin1String("# branch.ab "))) {
            // "+3 -1"
            const auto parts = line.mid(12).split(QLatin1Char(' '), Qt::SkipEmptyParts);
            for (const QString &part : parts) {
                if (part.startsWith(QLatin1Char('+')))
                    out.ahead = part.mid(1).toInt();
                else if (part.startsWith(QLatin1Char('-')))
                    out.behind = part.mid(1).toInt();
            }
        } else if (line.startsWith(QLatin1String("1 "))
            || line.startsWith(QLatin1String("2 "))) {
            // 1 XY sub mH mI mW hH hI path
            // 2 XY sub mH mI mW hH hI X<score> path<TAB>origPath
            const bool rename = line.startsWith(QLatin1String("2 "));
            const int fields = rename ? 9 : 8;
            const auto parts = line.split(QLatin1Char(' '));
            if (parts.size() < fields + 1)
                continue;
            GitFileChange c;
            const QString xy = parts.at(1);
            c.indexStatus = xy.at(0);
            c.worktreeStatus = xy.size() > 1 ? xy.at(1) : QLatin1Char('.');

            QString rest = parts.mid(fields).join(QLatin1Char(' '));
            if (rename) {
                const int tab = rest.indexOf(QLatin1Char('\t'));
                if (tab >= 0) {
                    c.originalPath = unquotePath(rest.mid(tab + 1));
                    rest = rest.left(tab);
                }
            }
            c.path = unquotePath(rest);
            out.changes.push_back(c);
        } else if (line.startsWith(QLatin1String("u "))) {
            const auto parts = line.split(QLatin1Char(' '));
            if (parts.size() < 11)
                continue;
            // u XY sub m1 m2 m3 mW h1 h2 h3 path
            GitFileChange c;
            c.conflicted = true;
            const QString xy = parts.at(1);
            c.indexStatus = xy.at(0);
            c.worktreeStatus = xy.size() > 1 ? xy.at(1) : QLatin1Char('U');
            c.path = unquotePath(parts.mid(10).join(QLatin1Char(' ')));
            out.changes.push_back(c);
        } else if (line.startsWith(QLatin1String("? "))) {
            GitFileChange c;
            c.untracked = true;
            c.path = unquotePath(line.mid(2));
            out.changes.push_back(c);
        }
    }

    std::sort(out.changes.begin(), out.changes.end(),
        [](const GitFileChange &a, const GitFileChange &b) { return a.path < b.path; });

    // A paused merge, revert, … leaves its marker in the git directory.
    const QString gitDir = QDir(dir).absoluteFilePath(
        runGit(dir, { QStringLiteral("rev-parse"), QStringLiteral("--git-dir") }).trimmed());
    const QDir g(gitDir);
    if (g.exists(QStringLiteral("rebase-merge")) || g.exists(QStringLiteral("rebase-apply")))
        out.operation = QStringLiteral("rebase");
    else if (g.exists(QStringLiteral("MERGE_HEAD")))
        out.operation = QStringLiteral("merge");
    else if (g.exists(QStringLiteral("REVERT_HEAD")))
        out.operation = QStringLiteral("revert");
    else if (g.exists(QStringLiteral("CHERRY_PICK_HEAD")))
        out.operation = QStringLiteral("cherry-pick");
    return out;
}

QString diff(const QString &dir, const QString &path, bool staged)
{
    if (!available())
        return QString();

    QStringList args { QStringLiteral("--no-pager"), QStringLiteral("diff"),
        QStringLiteral("--no-color") };
    if (staged)
        args << QStringLiteral("--cached");
    if (!path.isEmpty())
        args << QStringLiteral("--") << path;

    int exitCode = 0;
    QString out = runGit(dir, args, &exitCode, 30000);

    // An untracked file has no diff; show its contents instead so the pane is
    // never mysteriously empty.
    if (out.trimmed().isEmpty() && !staged && !path.isEmpty()) {
        const QString abs = QDir(dir).absoluteFilePath(path);
        QFile f(abs);
        if (QFileInfo(abs).isFile() && f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&f);
            const QStringList body = in.readAll().split(QLatin1Char('\n'));
            out = QStringLiteral("+++ %1\n").arg(path);
            for (const QString &l : body)
                out += QLatin1Char('+') + l + QLatin1Char('\n');
        }
    }
    return out;
}

QVector<GitCommit> log(const QString &dir, int limit, const QString &path)
{
    QVector<GitCommit> out;
    if (!available())
        return out;

    // Unit separator between fields, record separator between commits; the
    // body can span lines, so newlines cannot delimit anything.
    QStringList args { QStringLiteral("--no-pager"), QStringLiteral("log"),
        QStringLiteral("--max-count=%1").arg(limit),
        QStringLiteral("--date=format:%Y-%m-%d %H:%M"),
        QStringLiteral("--pretty=format:%H%x1f%h%x1f%an%x1f%ad%x1f%P%x1f%D%x1f%s%x1f%b%x1e") };
    if (!path.isEmpty())
        args << QStringLiteral("--follow") << QStringLiteral("--") << path;

    int exitCode = 0;
    const QString raw = runGit(dir, args, &exitCode, 30000);
    if (exitCode != 0)
        return out;

    const auto records = raw.split(QChar(0x1E), Qt::SkipEmptyParts);
    for (QString record : records) {
        if (record.startsWith(QLatin1Char('\n')))
            record.remove(0, 1);
        const auto fields = record.split(QChar(0x1F));
        if (fields.size() < 8)
            continue;
        GitCommit c;
        c.hash = fields.at(0);
        c.shortHash = fields.at(1);
        c.author = fields.at(2);
        c.date = fields.at(3);
        c.parentCount = int(fields.at(4).split(QLatin1Char(' '), Qt::SkipEmptyParts).size());
        c.refs = fields.at(5);
        c.subject = fields.at(6);
        c.body = fields.at(7).trimmed();
        out.push_back(c);
    }
    return out;
}

QVector<GitCommitFile> commitFiles(const QString &dir, const QString &hash)
{
    QVector<GitCommitFile> out;
    if (!available() || hash.isEmpty())
        return out;

    // -z keeps unusual paths intact: "M\0path\0" or "R100\0old\0new\0".
    int exitCode = 0;
    const QString raw = runGit(dir,
        { QStringLiteral("--no-pager"), QStringLiteral("show"), QStringLiteral("--format="),
            QStringLiteral("--name-status"), QStringLiteral("-z"), QStringLiteral("-M"),
            QStringLiteral("--diff-merges=first-parent"), hash },
        &exitCode, 30000);
    if (exitCode != 0)
        return out;

    QStringList parts = raw.split(QChar(0), Qt::KeepEmptyParts);
    for (int i = 0; i < parts.size(); ++i) {
        const QString code = parts.at(i).trimmed();
        if (code.isEmpty())
            continue;
        GitCommitFile f;
        f.status = code.at(0);
        const bool twoPaths = f.status == QLatin1Char('R') || f.status == QLatin1Char('C');
        if (twoPaths) {
            if (i + 2 >= parts.size())
                break;
            f.oldPath = parts.at(++i);
            f.path = parts.at(++i);
        } else {
            if (i + 1 >= parts.size())
                break;
            f.path = parts.at(++i);
        }
        out.push_back(f);
    }
    return out;
}

QString commitDiff(const QString &dir, const QString &hash, const QString &path)
{
    if (!available() || hash.isEmpty())
        return QString();
    QStringList args { QStringLiteral("--no-pager"), QStringLiteral("show"),
        QStringLiteral("--format="), QStringLiteral("--no-color"), QStringLiteral("-M"),
        QStringLiteral("--diff-merges=first-parent"), hash };
    if (!path.isEmpty())
        args << QStringLiteral("--") << path;
    return runGit(dir, args, nullptr, 30000);
}

QString compareDiff(const QString &dir, const QString &hash, const QString &path,
    const QString &to)
{
    if (!available() || hash.isEmpty())
        return QString();
    QStringList args { QStringLiteral("--no-pager"), QStringLiteral("diff"),
        QStringLiteral("--no-color"), QStringLiteral("-M"), hash, to };
    if (!path.isEmpty())
        args << QStringLiteral("--") << path;
    return runGit(dir, args, nullptr, 30000);
}

bool isPushed(const QString &dir, const QString &hash)
{
    if (!available() || hash.isEmpty())
        return false;
    int exitCode = 0;
    const QString raw = runGit(dir,
        { QStringLiteral("branch"), QStringLiteral("--remotes"), QStringLiteral("--contains"),
            hash },
        &exitCode);
    return exitCode == 0 && !raw.trimmed().isEmpty();
}

bool isMergedInto(const QString &dir, const QString &ref, const QString &into)
{
    int exitCode = 0;
    runGit(dir, { QStringLiteral("merge-base"), QStringLiteral("--is-ancestor"), ref, into },
        &exitCode);
    return exitCode == 0;
}

bool isValidBranchName(const QString &dir, const QString &name)
{
    if (name.trimmed().isEmpty() || name.startsWith(QLatin1Char('-')))
        return false;
    int exitCode = 0;
    runGit(dir, { QStringLiteral("check-ref-format"), QStringLiteral("--branch"), name },
        &exitCode);
    return exitCode == 0;
}

QVector<GitBranch> branches(const QString &dir)
{
    QVector<GitBranch> out;
    if (!available())
        return out;

    int exitCode = 0;
    const QString raw = runGit(dir,
        { QStringLiteral("for-each-ref"),
            QStringLiteral("--format=%(refname)%1f%(refname:short)%1f%(HEAD)%1f%(upstream:short)"
                           "%1f%(symref)%1f%(committerdate:format:%Y-%m-%d)%1f%(subject)"),
            QStringLiteral("refs/heads"), QStringLiteral("refs/remotes") },
        &exitCode);
    if (exitCode != 0)
        return out;

    const auto lines = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const auto f = line.split(QChar(0x1F));
        if (f.size() < 7 || !f.at(4).isEmpty())   // skip origin/HEAD and friends
            continue;
        GitBranch b;
        b.remote = f.at(0).startsWith(QLatin1String("refs/remotes/"));
        b.name = f.at(1);
        b.current = f.at(2) == QLatin1String("*");
        b.upstream = f.at(3);
        b.date = f.at(5);
        b.subject = f.at(6);
        out.push_back(b);
    }
    std::stable_sort(out.begin(), out.end(),
        [](const GitBranch &a, const GitBranch &b) { return !a.remote && b.remote; });
    return out;
}

QString readGitignore(const QString &dir)
{
    QFile f(QDir(dir).absoluteFilePath(QStringLiteral(".gitignore")));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(f.readAll());
}

// ── Mutating operations ──────────────────────────────────────────────────────

CommandRunner::Step init(const QString &dir)
{
    return gitStep(dir, QObject::tr("initialise a git repository"),
        { QStringLiteral("init"), QStringLiteral("--initial-branch=main") });
}

CommandRunner::Step stage(const QString &dir, const QStringList &paths)
{
    QStringList args { QStringLiteral("add"), QStringLiteral("--") };
    args << paths;
    return gitStep(dir, QObject::tr("stage %n path(s)", nullptr, int(paths.size())), args);
}

CommandRunner::Step unstage(const QString &dir, const QStringList &paths)
{
    QStringList args { QStringLiteral("restore"), QStringLiteral("--staged"),
        QStringLiteral("--") };
    args << paths;
    return gitStep(dir, QObject::tr("unstage %n path(s)", nullptr, int(paths.size())), args);
}

CommandRunner::Step commit(const QString &dir, const QString &message, bool amend)
{
    QStringList args { QStringLiteral("commit"), QStringLiteral("--message"), message };
    if (amend)
        args << QStringLiteral("--amend");
    return gitStep(dir, amend ? QObject::tr("amend the last commit") : QObject::tr("commit"),
        args);
}

CommandRunner::Step push(const QString &dir, const QString &branch, bool setUpstream)
{
    QStringList args { QStringLiteral("push") };
    if (setUpstream)
        args << QStringLiteral("--set-upstream") << QStringLiteral("origin") << branch;
    return gitStep(dir, QObject::tr("push"), args);
}

CommandRunner::Step pull(const QString &dir, bool allowMerge)
{
    if (allowMerge) {
        return gitStep(dir, QObject::tr("pull and merge"),
            { QStringLiteral("pull"), QStringLiteral("--no-rebase"), QStringLiteral("--no-edit") });
    }
    return gitStep(dir, QObject::tr("pull"),
        { QStringLiteral("pull"), QStringLiteral("--ff-only") });
}

CommandRunner::Step fetch(const QString &dir)
{
    return gitStep(dir, QObject::tr("fetch"),
        { QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune") });
}

CommandRunner::Step discard(const QString &dir, const QStringList &paths)
{
    QStringList args { QStringLiteral("checkout"), QStringLiteral("HEAD"), QStringLiteral("--") };
    args << paths;
    return gitStep(dir, QObject::tr("discard changes in %n path(s)", nullptr, int(paths.size())),
        args);
}

// ── Branches ─────────────────────────────────────────────────────────────────

CommandRunner::Step switchBranch(const QString &dir, const QString &name, bool remote)
{
    // For "origin/feature" git's own guessing creates a local "feature" that
    // tracks it (or switches to it if it already exists), which is what anyone
    // picking a remote branch wants.
    QString target = name;
    if (remote && name.contains(QLatin1Char('/')))
        target = name.mid(name.indexOf(QLatin1Char('/')) + 1);
    return gitStep(dir, QObject::tr("switch to %1").arg(target),
        { QStringLiteral("switch"), target });
}

CommandRunner::Step createBranch(const QString &dir, const QString &name,
    const QString &startPoint, bool switchTo)
{
    QStringList args;
    if (switchTo)
        args << QStringLiteral("switch") << QStringLiteral("--create") << name;
    else
        args << QStringLiteral("branch") << name;
    if (!startPoint.isEmpty())
        args << startPoint;
    return gitStep(dir, QObject::tr("create branch %1").arg(name), args);
}

CommandRunner::Step deleteBranch(const QString &dir, const QString &name, bool force)
{
    return gitStep(dir, QObject::tr("delete branch %1").arg(name),
        { QStringLiteral("branch"), force ? QStringLiteral("-D") : QStringLiteral("-d"), name });
}

CommandRunner::Step merge(const QString &dir, const QString &branch)
{
    return gitStep(dir, QObject::tr("merge %1").arg(branch),
        { QStringLiteral("merge"), QStringLiteral("--no-edit"), branch });
}

// ── Undo ─────────────────────────────────────────────────────────────────────

CommandRunner::Step revert(const QString &dir, const GitCommit &commit)
{
    QStringList args { QStringLiteral("revert"), QStringLiteral("--no-edit") };
    // A merge has to say which parent it is being undone against; the first
    // is the branch it was merged into.
    if (commit.isMerge())
        args << QStringLiteral("--mainline") << QStringLiteral("1");
    args << commit.hash;
    return gitStep(dir, QObject::tr("revert %1").arg(commit.shortHash), args);
}

CommandRunner::Step undoLastCommit(const QString &dir)
{
    return gitStep(dir, QObject::tr("undo the last commit"),
        { QStringLiteral("reset"), QStringLiteral("--soft"), QStringLiteral("HEAD~1") });
}

CommandRunner::Step restoreFile(const QString &dir, const QString &hash, const QString &path)
{
    return gitStep(dir, QObject::tr("restore %1").arg(path),
        { QStringLiteral("restore"), QStringLiteral("--source=") + hash,
            QStringLiteral("--worktree"), QStringLiteral("--"), path });
}

// ── Conflicts ────────────────────────────────────────────────────────────────

QVector<CommandRunner::Step> resolveConflict(const QString &dir, const GitStatus &status,
    const GitFileChange &change, ConflictSide side)
{
    const bool rebase = status.operation == QLatin1String("rebase");
    const bool wantOurs = (side == ConflictSide::Mine) != rebase;
    const bool chosenDeleted = wantOurs ? change.deletedByUs() : change.deletedByThem();

    if (chosenDeleted) {
        return { gitStep(dir, QObject::tr("resolve %1 by deleting it").arg(change.path),
            { QStringLiteral("rm"), QStringLiteral("--quiet"), QStringLiteral("--"),
                change.path }) };
    }
    return {
        gitStep(dir,
            side == ConflictSide::Mine ? QObject::tr("keep my version of %1").arg(change.path)
                                       : QObject::tr("take their version of %1").arg(change.path),
            { QStringLiteral("checkout"), wantOurs ? QStringLiteral("--ours")
                                                   : QStringLiteral("--theirs"),
                QStringLiteral("--"), change.path }),
        markResolved(dir, { change.path }),
    };
}

CommandRunner::Step markResolved(const QString &dir, const QStringList &paths)
{
    QStringList args { QStringLiteral("add"), QStringLiteral("--") };
    args << paths;
    return gitStep(dir, QObject::tr("mark %n path(s) resolved", nullptr, int(paths.size())),
        args);
}

CommandRunner::Step abortOperation(const QString &dir, const QString &operation)
{
    return gitStep(dir, QObject::tr("abort the %1").arg(operation),
        { operation, QStringLiteral("--abort") });
}

CommandRunner::Step continueOperation(const QString &dir, const QString &operation)
{
    // core.editor=true accepts the message git prepared instead of opening an
    // editor nobody can see.
    if (operation == QLatin1String("merge")) {
        return gitStep(dir, QObject::tr("finish the merge"),
            { QStringLiteral("commit"), QStringLiteral("--no-edit") });
    }
    return gitStep(dir, QObject::tr("continue the %1").arg(operation),
        { QStringLiteral("-c"), QStringLiteral("core.editor=true"), operation,
            QStringLiteral("--continue") });
}

QVector<CommandRunner::Step> setIdentity(const QString &dir, const QString &name,
    const QString &email)
{
    // Written to the repository, not globally, so the app never changes the
    // user's identity for anything outside this configuration tree.
    return {
        gitStep(dir, QObject::tr("set user.name"),
            { QStringLiteral("config"), QStringLiteral("user.name"), name }),
        gitStep(dir, QObject::tr("set user.email"),
            { QStringLiteral("config"), QStringLiteral("user.email"), email }),
    };
}

CommandRunner::Step markSafeDirectory(const QString &dir)
{
    return gitStep(dir, QObject::tr("mark %1 as a safe directory").arg(dir),
        { QStringLiteral("config"), QStringLiteral("--global"), QStringLiteral("--add"),
            QStringLiteral("safe.directory"), dir });
}

} // namespace GitRepo
} // namespace nixm
