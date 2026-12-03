// Parser tests. Plain assertions, no test framework, so the suite builds with
// nothing but Qt Core available.
#include "core/ConfigProject.h"
#include "core/NixFile.h"
#include "core/NixLexer.h"
#include "core/GitRepo.h"
#include "core/RebuildProgress.h"
#include "core/SystemOps.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>

using namespace nixm;

static int g_failures = 0;
static int g_checks = 0;

static void reportFail(const char *what, const QString &detail, int line)
{
    ++g_failures;
    QTextStream(stderr) << "FAIL (" << what << ") at line " << line << ": " << detail << "\n";
}

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        ++g_checks;                                                                                \
        if (!(cond))                                                                               \
            reportFail("CHECK", QStringLiteral(#cond), __LINE__);                                  \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        ++g_checks;                                                                                \
        const auto va = (a);                                                                       \
        const auto vb = (b);                                                                       \
        if (!(va == vb))                                                                           \
            reportFail("CHECK_EQ",                                                                 \
                QStringLiteral("%1 != %2").arg(toDebug(va), toDebug(vb)), __LINE__);               \
    } while (0)

static QString toDebug(const QString &s) { return QStringLiteral("\"%1\"").arg(s); }
static QString toDebug(int v) { return QString::number(v); }
static QString toDebug(bool v) { return v ? QStringLiteral("true") : QStringLiteral("false"); }
static QString toDebug(qsizetype v) { return QString::number(v); }

static NixFile fromText(const QString &text)
{
    NixFile f;
    f.setText(text);
    return f;
}

// ─────────────────────────────────────────────────────────────────────────────

static void testLexer()
{
    const QString src = R"NIX(
{ pkgs, ... }:
{
  # a comment with a ] bracket
  a = "string with ${pkgs.foo} and a ] and a \" quote";
  b = ''
    indented ''${escaped} and ] here
  '';
  c = ./relative/path.nix;
  d = ../../up/two.nix;
  e = /absolute/path;
  f = <nixpkgs>;
  g = a // b;
  h = 4 / 2;
  i = "https://example.com/x";
}
)NIX";
    const auto toks = tokenize(src);
    int paths = 0;
    int strings = 0;
    int indent = 0;
    int comments = 0;
    bool sawUpdate = false;
    for (const Token &t : toks) {
        if (t.kind == TokKind::Path)
            ++paths;
        if (t.kind == TokKind::String)
            ++strings;
        if (t.kind == TokKind::IndentStr)
            ++indent;
        if (t.kind == TokKind::Comment)
            ++comments;
        if (t.isPunct("//"))
            sawUpdate = true;
    }
    CHECK_EQ(paths, 4);        // ./x, ../../x, /absolute/path, <nixpkgs>
    CHECK_EQ(strings, 2);
    CHECK_EQ(indent, 1);
    CHECK_EQ(comments, 1);
    CHECK(sawUpdate);

    // `4 / 2` must not become a path.
    bool sawDivision = false;
    for (const Token &t : toks)
        if (t.isPunct("/"))
            sawDivision = true;
    CHECK(sawDivision);
}

static void testImports()
{
    const QString src = R"NIX({ pkgs, ... }:

{
    imports = [
        ./hardware-configuration.nix

        # ── Common ───────────────────────────────────────────────
        ../../modules/common/nix.nix
        ../../modules/common/audio.nix

        # ── Services ─────────────────────────────────────────────
        ../../modules/services/docker.nix
        #../../modules/services/ollama.nix
    ];

    networking.hostName = "main-pc";
    system.stateVersion = "24.05";
}
)NIX";
    NixFile f = fromText(src);
    CHECK(f.hasImportsList());
    CHECK_EQ(f.imports().size(), qsizetype(5));
    CHECK_EQ(f.imports().at(0).text, QStringLiteral("./hardware-configuration.nix"));
    CHECK_EQ(f.imports().at(0).section, QString());
    CHECK_EQ(f.imports().at(1).section, QStringLiteral("Common"));
    CHECK_EQ(f.imports().at(2).text, QStringLiteral("../../modules/common/audio.nix"));
    CHECK_EQ(f.imports().at(3).section, QStringLiteral("Services"));
    CHECK_EQ(f.imports().at(4).enabled, false);
    CHECK_EQ(f.imports().at(4).text, QStringLiteral("../../modules/services/ollama.nix"));
    CHECK_EQ(f.importSections().join(QLatin1Char(',')), QStringLiteral("Common,Services"));

    // Enable a commented-out import; everything else must stay byte-identical.
    f.setImportEnabled(QStringLiteral("../../modules/services/ollama.nix"), true);
    CHECK(f.text().contains(QStringLiteral("        ../../modules/services/ollama.nix\n")));
    CHECK(!f.text().contains(QStringLiteral("#../../modules/services/ollama.nix")));
    CHECK(f.text().contains(QStringLiteral("# ── Services ─")));

    // …and back again.
    f.setImportEnabled(QStringLiteral("../../modules/services/ollama.nix"), false);
    CHECK_EQ(f.text(), src);

    // Add into a named section.
    f.addImport(QStringLiteral("../../modules/common/ssh.nix"), QStringLiteral("Common"));
    const int nixIdx = f.text().indexOf(QStringLiteral("common/ssh.nix"));
    const int svcIdx = f.text().indexOf(QStringLiteral("── Services ─"));
    CHECK(nixIdx > 0);
    CHECK(nixIdx < svcIdx);   // landed in the Common block, not at the end
    CHECK(f.text().contains(QStringLiteral("        ../../modules/common/ssh.nix")));

    f.removeImport(QStringLiteral("../../modules/common/ssh.nix"));
    CHECK_EQ(f.text(), src);
}

static void testPackages()
{
    const QString src = R"NIX({ pkgs, ... }:

{
    environment.systemPackages = with pkgs; [
        vim
        git
        uutils-coreutils-noprefix    # Rust coreutils
        kdePackages.filelight
        #obs-studio
        (python3.withPackages (ps: with ps; [ websockets ]))
    ];

    fonts.packages = with pkgs; [
        fira-code
    ];
}
)NIX";
    NixFile f = fromText(src);
    const NixList *list = f.findList(QStringLiteral("environment.systemPackages"));
    CHECK(list != nullptr);
    if (!list)
        return;
    CHECK_EQ(list->withExpr, QStringLiteral("pkgs"));
    CHECK_EQ(list->isPackageList, true);
    CHECK_EQ(list->entries.size(), qsizetype(6));
    CHECK_EQ(list->entries.at(0).expr, QStringLiteral("vim"));
    CHECK_EQ(list->entries.at(2).comment, QStringLiteral("Rust coreutils"));
    CHECK_EQ(list->entries.at(3).expr, QStringLiteral("kdePackages.filelight"));
    CHECK_EQ(list->entries.at(4).enabled, false);
    CHECK_EQ(list->entries.at(4).expr, QStringLiteral("obs-studio"));
    CHECK_EQ(list->entries.at(5).expr,
        QStringLiteral("(python3.withPackages (ps: with ps; [ websockets ]))"));

    CHECK_EQ(f.packageLists().size(), qsizetype(2));

    f.addPackage(QStringLiteral("environment.systemPackages"), QStringLiteral("htop"),
        QStringLiteral("added by nixos-manager"));
    CHECK(f.text().contains(QStringLiteral("        htop  # added by nixos-manager")));
    // Appended after the last entry, before the closing bracket.
    CHECK(f.text().indexOf(QStringLiteral("htop"))
        < f.text().indexOf(QStringLiteral("    ];\n\n    fonts")));

    f.removePackage(QStringLiteral("environment.systemPackages"), QStringLiteral("htop"));
    CHECK_EQ(f.text(), src);

    f.setPackageEnabled(QStringLiteral("environment.systemPackages"), QStringLiteral("git"), false);
    CHECK(f.text().contains(QStringLiteral("        #git\n")));
    f.setPackageEnabled(QStringLiteral("environment.systemPackages"), QStringLiteral("git"), true);
    CHECK_EQ(f.text(), src);

    // Comments keep their trailing note across a disable/enable round trip.
    f.setPackageEnabled(QStringLiteral("environment.systemPackages"),
        QStringLiteral("uutils-coreutils-noprefix"), false);
    CHECK(f.text().contains(QStringLiteral("#uutils-coreutils-noprefix  # Rust coreutils")));
}

static void testAttributes()
{
    const QString src = R"NIX({ pkgs, ... }:

{
    networking.hostName = "main-pc";

    users.users.justin = {
        isNormalUser = true;
        description  = "Justin";
        extraGroups  = [ "wheel" "docker" ];
    };

    services.teamviewer.enable = true;
    nixos.pkgs.wallpaper-engine-kde-plugin.enable = true;
    system.stateVersion = "24.05";
}
)NIX";
    NixFile f = fromText(src);
    const AttrEntry *host = f.findAttr(QStringLiteral("networking.hostName"));
    CHECK(host != nullptr);
    if (host)
        CHECK_EQ(host->unquoted(), QStringLiteral("main-pc"));

    // Nested attrsets contribute their prefix.
    const AttrEntry *desc = f.findAttr(QStringLiteral("users.users.justin.description"));
    CHECK(desc != nullptr);
    if (desc)
        CHECK_EQ(desc->unquoted(), QStringLiteral("Justin"));
    CHECK(f.findAttr(QStringLiteral("users.users.justin.isNormalUser")) != nullptr);
    CHECK(f.findList(QStringLiteral("users.users.justin.extraGroups")) != nullptr);

    f.setAttribute(QStringLiteral("networking.hostName"), QStringLiteral("\"laptop\""));
    CHECK(f.text().contains(QStringLiteral("networking.hostName = \"laptop\";")));

    f.setAttribute(QStringLiteral("services.teamviewer.enable"), QStringLiteral("false"));
    CHECK(f.text().contains(QStringLiteral("services.teamviewer.enable = false;")));

    // A brand new attribute is appended just before the body's closing brace.
    f.setAttribute(QStringLiteral("services.openssh.enable"), QStringLiteral("true"));
    CHECK(f.text().contains(QStringLiteral("    services.openssh.enable = true;\n}")));

    f.removeAttribute(QStringLiteral("services.openssh.enable"));
    CHECK(!f.text().contains(QStringLiteral("services.openssh.enable")));
}

static void testOptionDeclarations()
{
    const QString src = R"NIX({ config, lib, pkgs, ... }:

let
    thing = pkgs.hello;
in
{
    options.nixos = {
        pkgs.wallpaper-engine-kde-plugin = {
            enable = lib.mkOption {
                type = lib.types.bool;
                default = false;
                example = true;
                description = "Enable wallpaper-engine-kde-plugin.";
            };
        };
    };

    config = lib.mkIf (config.nixos.pkgs.wallpaper-engine-kde-plugin.enable) {
        environment.systemPackages = with pkgs; [
            thing
        ];
    };
}
)NIX";
    NixFile f = fromText(src);
    CHECK_EQ(f.optionDecls().size(), qsizetype(1));
    if (!f.optionDecls().isEmpty()) {
        const OptionDecl &o = f.optionDecls().first();
        CHECK_EQ(o.path, QStringLiteral("nixos.pkgs.wallpaper-engine-kde-plugin.enable"));
        CHECK_EQ(o.defaultValue, QStringLiteral("false"));
        CHECK_EQ(o.description, QStringLiteral("Enable wallpaper-engine-kde-plugin."));
        CHECK(o.type.contains(QStringLiteral("bool")));
    }

    // The list hidden behind `lib.mkIf` is still found, with `config.` stripped.
    const NixList *l = f.findList(QStringLiteral("environment.systemPackages"));
    CHECK(l != nullptr);
    if (l)
        CHECK_EQ(l->entries.size(), qsizetype(1));
}

static void testAttrSetInsertion()
{
    // The alignment of the existing members has to be carried over.
    const QString src = R"NIX({
    outputs = { self, nixpkgs, ... }@inputs:
    let mkHost = hostModule: nixpkgs.lib.nixosSystem { modules = [ hostModule ]; };
    in {
        nixosConfigurations = {
            main-pc             = mkHost ./hosts/main-pc;
            t420                = mkHost ./hosts/t420;
        };
    };
}
)NIX";
    NixFile f = fromText(src);

    const NixAttrSet *set = f.findSet(QStringLiteral("outputs.nixosConfigurations"));
    CHECK(set != nullptr);

    CHECK(f.addToAttrSet(QStringLiteral("outputs.nixosConfigurations"),
        QStringLiteral("laptop"), QStringLiteral("mkHost ./hosts/laptop")));
    CHECK(f.text().contains(
        QStringLiteral("            laptop              = mkHost ./hosts/laptop;")));

    // It lands inside the set, after the last member.
    const int laptop = f.text().indexOf(QStringLiteral("laptop  "));
    const int closing = f.text().indexOf(QStringLiteral("        };"));
    CHECK(laptop > 0);
    CHECK(laptop < closing);
    CHECK(f.findAttr(QStringLiteral("outputs.nixosConfigurations.laptop")) != nullptr);

    // Adding the same name again updates the value rather than duplicating it.
    CHECK(f.addToAttrSet(QStringLiteral("outputs.nixosConfigurations"),
        QStringLiteral("laptop"), QStringLiteral("mkHost ./hosts/other")));
    CHECK(f.text().contains(QStringLiteral("mkHost ./hosts/other")));
    CHECK(!f.text().contains(QStringLiteral("mkHost ./hosts/laptop")));
    CHECK_EQ(f.text().count(QStringLiteral("laptop ")), 1);

    // An unknown set is reported rather than silently appended somewhere.
    CHECK(!f.addToAttrSet(QStringLiteral("nope.missing"), QStringLiteral("x"),
        QStringLiteral("1")));
}

static void testOptionEditing()
{
    const QString src = R"NIX({ pkgs, ... }:

{
    networking.hostName = "main-pc";
    services.teamviewer.enable = true;

    users.users.justin = {
        isNormalUser = true;
        description  = "Justin";
    };
}
)NIX";
    NixFile f = fromText(src);

    // Edit in place.
    CHECK(f.setAttribute(QStringLiteral("services.teamviewer.enable"),
        QStringLiteral("false")));
    CHECK(f.text().contains(QStringLiteral("services.teamviewer.enable = false;")));

    // Edit a value nested inside an attrset, without disturbing its siblings.
    CHECK(f.setAttribute(QStringLiteral("users.users.justin.description"),
        QStringLiteral("\"Justin R\"")));
    CHECK(f.text().contains(QStringLiteral("description  = \"Justin R\";")));
    CHECK(f.text().contains(QStringLiteral("isNormalUser = true;")));

    // Add a brand new one.
    CHECK(f.setAttribute(QStringLiteral("services.openssh.enable"), QStringLiteral("true")));
    CHECK(f.text().contains(QStringLiteral("    services.openssh.enable = true;\n}")));

    // Remove it again; the rest of the file is untouched.
    CHECK(f.removeAttribute(QStringLiteral("services.openssh.enable")));
    CHECK(!f.text().contains(QStringLiteral("openssh")));
    CHECK(f.text().contains(QStringLiteral("networking.hostName = \"main-pc\";")));

    // Removing a nested option leaves the enclosing set intact.
    CHECK(f.removeAttribute(QStringLiteral("users.users.justin.description")));
    CHECK(!f.text().contains(QStringLiteral("Justin R")));
    CHECK(f.findAttr(QStringLiteral("users.users.justin.isNormalUser")) != nullptr);
}

static void testFlakeHosts()
{
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString root = dir.path();
    QDir(root).mkpath(QStringLiteral("hosts/main-pc"));
    QDir(root).mkpath(QStringLiteral("hosts/t420"));
    QDir(root).mkpath(QStringLiteral("modules/common"));
    QDir(root).mkpath(QStringLiteral("modules/desktop"));

    auto write = [](const QString &p, const QString &c) {
        QFile f(p);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream(&f) << c;
        }
    };

    write(root + QStringLiteral("/flake.nix"), R"NIX({
    description = "Nixos config flake";

    inputs = {
        nixpkgs.url = "github:nixos/nixpkgs/nixos-unstable";
        nixpkgs-stable.url = "github:nixos/nixpkgs/nixos-25.05";
    };

    outputs = { self, nixpkgs, nixpkgs-stable, ... }@inputs:
    let mkHost = hostModule: nixpkgs.lib.nixosSystem {
            specialArgs = { inherit inputs; };
            modules = [
                hostModule
                ./plugins/wallpaper-engine-kde-plugin.nix
            ];
        };
    in {
        nixosConfigurations = {
            main-pc = mkHost ./hosts/main-pc;
            t420    = mkHost ./hosts/t420;
        };
    };
}
)NIX");
    write(root + QStringLiteral("/hosts/main-pc/default.nix"),
        QStringLiteral("{ ... }:\n{\n  networking.hostName = \"main-pc\";\n}\n"));
    write(root + QStringLiteral("/hosts/t420/default.nix"),
        QStringLiteral("{ ... }:\n{\n  networking.hostName = \"t420\";\n}\n"));
    write(root + QStringLiteral("/modules/common/nix.nix"), QStringLiteral("{ ... }:\n{\n}\n"));
    write(root + QStringLiteral("/modules/desktop/plasma6.nix"),
        QStringLiteral("{ pkgs, ... }:\n{\n  environment.systemPackages = with pkgs; [ vim ];\n}\n"));

    ConfigProject project;
    QString err;
    CHECK(project.open(root, &err));
    CHECK_EQ(project.kind() == ConfigProject::Flake, true);
    CHECK_EQ(project.hosts().size(), qsizetype(2));
    if (project.hosts().size() == 2) {
        CHECK_EQ(project.hosts().at(0).name, QStringLiteral("main-pc"));
        CHECK(project.hosts().at(0).entryFile.endsWith(QStringLiteral("hosts/main-pc/default.nix")));
    }
    CHECK_EQ(project.modules().size(), qsizetype(2));
    for (const ModuleInfo &m : project.modules())
        CHECK(!m.relPath.startsWith(QStringLiteral("hosts/")));
    CHECK_EQ(project.nixpkgsChannel(), QStringLiteral("nixos-unstable"));
    CHECK_EQ(project.flakeInputs().size(), qsizetype(2));
}

static void testSingleFileProject()
{
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString root = dir.path();
    QFile f(root + QStringLiteral("/configuration.nix"));
    CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream(&f) << R"NIX({ config, pkgs, ... }:
{
  imports = [ ./hardware-configuration.nix ];
  networking.hostName = "nixos";
  environment.systemPackages = with pkgs; [ vim wget ];
  system.stateVersion = "24.05";
}
)NIX";
    f.close();

    ConfigProject project;
    QString err;
    CHECK(project.open(root, &err));
    CHECK_EQ(project.kind() == ConfigProject::SingleFile, true);
    CHECK_EQ(project.hosts().size(), qsizetype(1));
    if (!project.hosts().isEmpty())
        CHECK_EQ(project.hosts().at(0).name, QStringLiteral("nixos"));

    // The entry file must not be offered as a module of itself: importing
    // ./configuration.nix into configuration.nix is infinite recursion.
    for (const ModuleInfo &m : project.modules())
        CHECK(!m.absPath.endsWith(QStringLiteral("configuration.nix")));

    // A real module alongside it still shows up.
    QFile extra(root + QStringLiteral("/desktop.nix"));
    CHECK(extra.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream(&extra) << QStringLiteral("{ ... }:\n{\n}\n");
    extra.close();
    project.rescan();
    CHECK_EQ(project.modules().size(), qsizetype(1));
    if (!project.modules().isEmpty())
        CHECK_EQ(project.modules().at(0).name, QStringLiteral("desktop"));
}

// ─────────────────────────────────────────────────────────────────────────────

namespace {

/// A small flake tree: two hosts, three modules, one of them pulled in by the
/// flake itself.
struct TempTree {
    QTemporaryDir dir;

    QString root() const { return dir.path(); }
    QString at(const QString &rel) const { return QDir(dir.path()).absoluteFilePath(rel); }

    static void write(const QString &path, const QString &content)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&f) << content;
    }

    TempTree()
    {
        write(at(QStringLiteral("flake.nix")), R"NIX({
    inputs.nixpkgs.url = "github:nixos/nixpkgs/nixos-unstable";

    outputs = { self, nixpkgs, ... }@inputs:
    let mkHost = hostModule: nixpkgs.lib.nixosSystem {
            modules = [
                hostModule
                ./modules/common/nix.nix
            ];
        };
    in {
        nixosConfigurations = {
            main-pc = mkHost ./hosts/main-pc;
            t420    = mkHost ./hosts/t420;
        };
    };
}
)NIX");
        write(at(QStringLiteral("hosts/main-pc/default.nix")), R"NIX({ ... }:
{
    imports = [
        ../../modules/desktop/plasma6.nix
        ../../modules/desktop/fonts.nix
    ];

    networking.hostName = "main-pc";
}
)NIX");
        write(at(QStringLiteral("hosts/t420/default.nix")), R"NIX({ ... }:
{
    imports = [
        ../../modules/desktop/plasma6.nix
    ];

    networking.hostName = "t420";
}
)NIX");
        write(at(QStringLiteral("modules/common/nix.nix")),
            QStringLiteral("{ ... }:\n{\n}\n"));
        write(at(QStringLiteral("modules/desktop/plasma6.nix")),
            QStringLiteral("{ ... }:\n{\n}\n"));
        write(at(QStringLiteral("modules/desktop/fonts.nix")),
            QStringLiteral("{ ... }:\n{\n}\n"));
    }
};

} // namespace

static void testFileReferences()
{
    TempTree tree;
    CHECK(tree.dir.isValid());

    ConfigProject project;
    QString err;
    CHECK(project.open(tree.root(), &err));

    // A module imported by two hosts is reported once per host.
    const auto plasma = project.referencesTo(tree.at(QStringLiteral("modules/desktop/plasma6.nix")));
    CHECK_EQ(plasma.size(), qsizetype(2));
    for (const FileReference &r : plasma) {
        CHECK(r.kind == ReferenceKind::Import);
        CHECK(r.rewritable());
        CHECK(r.enabled);
        CHECK(r.relFile.startsWith(QStringLiteral("hosts/")));
        CHECK_EQ(r.literal, QStringLiteral("../../modules/desktop/plasma6.nix"));
    }

    // The flake's shared `modules = [ … ]` counts too, and is not an import.
    const auto common = project.referencesTo(tree.at(QStringLiteral("modules/common/nix.nix")));
    CHECK_EQ(common.size(), qsizetype(1));
    if (!common.isEmpty()) {
        CHECK_EQ(common.first().relFile, QStringLiteral("flake.nix"));
        CHECK(common.first().kind == ReferenceKind::ListEntry);
        CHECK(common.first().rewritable());
        CHECK(common.first().owner.endsWith(QStringLiteral("modules")));
    }

    // A host directory is named by `main-pc = mkHost ./hosts/main-pc;`, which is
    // a binding rather than a list entry: reported, but never rewritten for you.
    const auto host = project.referencesTo(tree.at(QStringLiteral("hosts/main-pc")));
    CHECK_EQ(host.size(), qsizetype(1));
    if (!host.isEmpty()) {
        CHECK(host.first().kind == ReferenceKind::Binding);
        CHECK(!host.first().rewritable());
        CHECK(host.first().owner.endsWith(QStringLiteral("nixosConfigurations.main-pc")));
    }

    // Nothing points at a module no one imports.
    TempTree::write(tree.at(QStringLiteral("modules/desktop/orphan.nix")),
        QStringLiteral("{ ... }:\n{\n}\n"));
    project.rescan();
    CHECK_EQ(project.referencesTo(tree.at(QStringLiteral("modules/desktop/orphan.nix"))).size(),
        qsizetype(0));

    CHECK(project.containsPath(tree.at(QStringLiteral("modules/common/nix.nix"))));
    CHECK(!project.containsPath(tree.root()));
    CHECK(!project.containsPath(QStringLiteral("/etc/passwd")));
}

static void testDeleteFiles()
{
    TempTree tree;
    CHECK(tree.dir.isValid());

    ConfigProject project;
    QString err;
    CHECK(project.open(tree.root(), &err));

    const QString plasma = tree.at(QStringLiteral("modules/desktop/plasma6.nix"));
    const QString mainPc = tree.at(QStringLiteral("hosts/main-pc/default.nix"));

    DeleteRequest request;
    request.paths = { plasma };
    request.toTrash = false;   // a test must not depend on a desktop trash
    request.references = ReferenceAction::Remove;

    DeleteResult result;
    CHECK(project.deleteFiles(request, &result));
    CHECK_EQ(result.deleted.size(), qsizetype(1));
    CHECK_EQ(result.errors.size(), qsizetype(0));
    CHECK(!QFileInfo::exists(plasma));

    // Both hosts lost the import; the neighbouring one is untouched.
    CHECK_EQ(result.editedFiles.size(), qsizetype(2));
    NixFile *host = project.file(mainPc);
    CHECK(host != nullptr);
    if (host) {
        CHECK(host->isDirty());
        CHECK(!host->text().contains(QStringLiteral("plasma6")));
        CHECK(host->text().contains(QStringLiteral("../../modules/desktop/fonts.nix")));
    }
    // And the module is out of the project's list.
    for (const ModuleInfo &m : project.modules())
        CHECK(m.name != QStringLiteral("plasma6"));

    // Deleting the same path twice is reported, not repeated.
    DeleteResult again;
    CHECK(!project.deleteFiles(request, &again));
    CHECK_EQ(again.errors.size(), qsizetype(1));
}

static void testDeleteKeepsCommentedImports()
{
    TempTree tree;
    CHECK(tree.dir.isValid());

    ConfigProject project;
    QString err;
    CHECK(project.open(tree.root(), &err));

    const QString fonts = tree.at(QStringLiteral("modules/desktop/fonts.nix"));

    DeleteRequest request;
    request.paths = { fonts };
    request.toTrash = false;
    request.references = ReferenceAction::Disable;

    DeleteResult result;
    CHECK(project.deleteFiles(request, &result));
    CHECK(!QFileInfo::exists(fonts));

    NixFile *host = project.file(tree.at(QStringLiteral("hosts/main-pc/default.nix")));
    CHECK(host != nullptr);
    if (host)
        CHECK(host->text().contains(QStringLiteral("#../../modules/desktop/fonts.nix")));
}

static void testDeleteDirectoryAndRefusals()
{
    TempTree tree;
    CHECK(tree.dir.isValid());

    ConfigProject project;
    QString err;
    CHECK(project.open(tree.root(), &err));
    CHECK_EQ(project.hosts().size(), qsizetype(2));

    const QString hostDir = tree.at(QStringLiteral("hosts/t420"));
    CHECK_EQ(project.nixFilesUnder(hostDir).size(), qsizetype(1));

    DeleteRequest request;
    request.paths = { hostDir };
    request.toTrash = false;
    request.references = ReferenceAction::Remove;

    DeleteResult result;
    CHECK(project.deleteFiles(request, &result));
    CHECK(!QFileInfo::exists(hostDir));

    // flake.nix still registers the host — that is the caller's job — but the
    // shared modules list no longer mentions anything below the directory.
    NixFile *flake = project.file(tree.at(QStringLiteral("flake.nix")));
    CHECK(flake != nullptr);
    if (flake)
        CHECK(flake->text().contains(QStringLiteral("t420    = mkHost ./hosts/t420;")));
    CHECK_EQ(result.leftBehind.size(), qsizetype(1));
    if (!result.leftBehind.isEmpty())
        CHECK(result.leftBehind.first().contains(QStringLiteral("nixosConfigurations.t420")));

    // Paths outside the tree are refused rather than deleted.
    QTemporaryDir outside;
    CHECK(outside.isValid());
    const QString stranger = QDir(outside.path()).absoluteFilePath(QStringLiteral("other.nix"));
    TempTree::write(stranger, QStringLiteral("{ ... }:\n{\n}\n"));

    DeleteRequest refused;
    refused.paths = { stranger };
    refused.toTrash = false;
    DeleteResult refusedResult;
    CHECK(!project.deleteFiles(refused, &refusedResult));
    CHECK_EQ(refusedResult.errors.size(), qsizetype(1));
    CHECK(QFileInfo::exists(stranger));
}

static void testRemovePathAsRootGuard()
{
    // A nested path inside the tree is fine.
    const auto ok = SystemOps::removePathAsRoot(QStringLiteral("/etc/nixos/modules/foo.nix"));
    CHECK_EQ(ok.program, QStringLiteral("rm"));
    CHECK(ok.args.contains(QStringLiteral("--")));

    // Anything that could take the machine with it is refused.
    for (const QString &bad : { QString(), QStringLiteral("/"), QStringLiteral("/etc"),
             QStringLiteral("relative/path"), QStringLiteral("/etc/nixos/..") }) {
        CHECK(SystemOps::removePathAsRoot(bad).program.isEmpty());
    }
}


// ── Rebuild progress ─────────────────────────────────────────────────────────

static void testRebuildProgress()
{
    RebuildProgress p;
    CHECK_EQ(p.percent(), -1);
    CHECK(!p.feed(QStringLiteral("building the system configuration...\n")));
    CHECK_EQ(int(p.phase()), int(RebuildProgress::Evaluating));

    // Split mid-line on purpose: output arrives in arbitrary chunks.
    CHECK(p.feed(QStringLiteral("these 2 derivations will be built:\n  /nix/store/aaa.drv\n"
                                "this path will be fetched (1.0 MiB download):\n  /nix/st")));
    CHECK_EQ(int(p.phase()), int(RebuildProgress::Building));
    CHECK_EQ(p.percent(), 0);
    p.feed(QStringLiteral("ore/x\ncopying path '/nix/store/0123456789abcdfghijklmnpqrsvwxyz-glibc-2.40'"
                          " from 'https://cache.nixos.org'...\n"));
    CHECK_EQ(p.percent(), 0);
    CHECK(p.description().contains(QStringLiteral("glibc-2.40")));
    p.feed(QStringLiteral(
        "building '/nix/store/0123456789abcdfghijklmnpqrsvwxyz-etc.drv'...\n"));
    CHECK_EQ(p.percent(), 30);
    p.feed(QStringLiteral(
        "building '/nix/store/0123456789abcdfghijklmnpqrsvwxyz-nixos-system-pc.drv'...\n"));
    CHECK_EQ(p.percent(), 60);
    CHECK(p.description().startsWith(QStringLiteral("Downloading 1 of 1, building 2 of 2")));
    CHECK(p.description().endsWith(QStringLiteral("nixos-system-pc")));

    p.feed(QStringLiteral("\x1B[1mactivating the configuration...\x1B[0m\r\n"));
    CHECK_EQ(int(p.phase()), int(RebuildProgress::Activating));
    p.feed(QStringLiteral("Done. The new configuration is /nix/store/x\n"));
    CHECK_EQ(p.percent(), 100);

    p.reset();
    CHECK_EQ(p.percent(), -1);
    // A dry run only says what *would* happen; that is not a plan to track.
    p.feed(QStringLiteral("these 3 derivations would be built:\n"));
    CHECK_EQ(int(p.phase()), int(RebuildProgress::Evaluating));
}

// ── Git ──────────────────────────────────────────────────────────────────────

static QString git(const QString &dir, const QStringList &args, int *exitCode = nullptr)
{
    return CommandRunner::captureOutput(QStringLiteral("git"), args, dir, 20000, exitCode);
}

static bool runSteps(const QVector<CommandRunner::Step> &steps)
{
    for (const auto &step : steps) {
        int code = 0;
        const QString out = CommandRunner::captureOutput(step.program, step.args, step.workDir,
            20000, &code);
        if (code != 0) {
            QTextStream(stderr) << "step failed: " << step.args.join(QLatin1Char(' ')) << "\n"
                                << out;
            return false;
        }
    }
    return true;
}

static void writeFile(const QString &path, const QString &text)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    f.write(text.toUtf8());
}

static QString readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(f.readAll());
}

static void commitAll(const QString &dir, const QString &message)
{
    git(dir, { QStringLiteral("add"), QStringLiteral("--all") });
    git(dir, { QStringLiteral("commit"), QStringLiteral("--quiet"), QStringLiteral("-m"), message });
}

static void testGit()
{
    if (!GitRepo::available())
        return;

    QTemporaryDir tmp;
    const QString dir = tmp.path();
    git(dir, { QStringLiteral("init"), QStringLiteral("--quiet"),
                 QStringLiteral("--initial-branch=main") });
    git(dir, { QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test") });
    git(dir, { QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@e.st") });
    git(dir, { QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false") });

    const QString host = dir + QStringLiteral("/host.nix");
    writeFile(host, QStringLiteral("{ a = 1; }\n"));
    writeFile(dir + QStringLiteral("/old name.nix"), QStringLiteral("{ x = 1; y = 2; z = 3; }\n"));
    commitAll(dir, QStringLiteral("First"));

    writeFile(host, QStringLiteral("{ a = 2; }\n"));
    git(dir, { QStringLiteral("mv"), QStringLiteral("old name.nix"), QStringLiteral("new name.nix") });
    commitAll(dir, QStringLiteral("Second\n\nWith a body\nover two lines"));

    // Log: newest first, body kept intact, file history filtered.
    auto commits = GitRepo::log(dir, 10);
    CHECK_EQ(commits.size(), qsizetype(2));
    CHECK_EQ(commits.at(0).subject, QStringLiteral("Second"));
    CHECK_EQ(commits.at(0).body, QStringLiteral("With a body\nover two lines"));
    CHECK_EQ(commits.at(0).parentCount, 1);
    CHECK_EQ(commits.at(1).parentCount, 0);
    CHECK(commits.at(0).refs.contains(QStringLiteral("main")));
    CHECK_EQ(GitRepo::log(dir, 10, QStringLiteral("new name.nix")).size(), qsizetype(2));

    // What a commit touched, renames included.
    const auto files = GitRepo::commitFiles(dir, commits.at(0).hash);
    CHECK_EQ(files.size(), qsizetype(2));
    bool sawRename = false;
    for (const auto &f : files) {
        if (f.status == QLatin1Char('R')) {
            sawRename = true;
            CHECK_EQ(f.oldPath, QStringLiteral("old name.nix"));
            CHECK_EQ(f.path, QStringLiteral("new name.nix"));
        }
    }
    CHECK(sawRename);
    CHECK_EQ(GitRepo::commitFiles(dir, commits.at(1).hash).size(), qsizetype(2));
    CHECK(GitRepo::commitDiff(dir, commits.at(0).hash, QStringLiteral("host.nix"))
              .contains(QStringLiteral("+{ a = 2; }")));
    CHECK(GitRepo::compareDiff(dir, commits.at(1).hash, QStringLiteral("host.nix"))
              .contains(QStringLiteral("-{ a = 1; }")));
    CHECK(!GitRepo::isPushed(dir, commits.at(0).hash));

    // Restore a file to an old version, as an uncommitted change.
    CHECK(runSteps({ GitRepo::restoreFile(dir, commits.at(1).hash, QStringLiteral("host.nix")) }));
    CHECK_EQ(readFile(host), QStringLiteral("{ a = 1; }\n"));
    git(dir, { QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("host.nix") });

    // Revert, then undo that revert commit again.
    CHECK(runSteps({ GitRepo::revert(dir, commits.at(0)) }));
    CHECK_EQ(readFile(host), QStringLiteral("{ a = 1; }\n"));
    CHECK_EQ(GitRepo::log(dir, 10).size(), qsizetype(3));
    CHECK(runSteps({ GitRepo::undoLastCommit(dir) }));
    CHECK_EQ(GitRepo::log(dir, 10).size(), qsizetype(2));
    CHECK(GitRepo::status(dir).stagedCount() > 0);   // the undone change stays staged
    git(dir, { QStringLiteral("reset"), QStringLiteral("--hard"), QStringLiteral("--quiet") });

    // Branches.
    CHECK(runSteps({ GitRepo::createBranch(dir, QStringLiteral("laptop"), QString(), true) }));
    auto branches = GitRepo::branches(dir);
    CHECK_EQ(branches.size(), qsizetype(2));
    for (const auto &b : branches)
        CHECK_EQ(b.current, b.name == QStringLiteral("laptop"));
    writeFile(host, QStringLiteral("{ a = 3; }\n"));
    commitAll(dir, QStringLiteral("Laptop change"));
    CHECK(runSteps({ GitRepo::switchBranch(dir, QStringLiteral("main"), false) }));
    writeFile(host, QStringLiteral("{ a = 4; }\n"));
    commitAll(dir, QStringLiteral("Main change"));

    // A merge that conflicts, resolved by keeping our side.
    CHECK(!runSteps({ GitRepo::merge(dir, QStringLiteral("laptop")) }));
    GitStatus st = GitRepo::status(dir);
    CHECK_EQ(st.operation, QStringLiteral("merge"));
    CHECK_EQ(st.conflictCount(), 1);
    CHECK(st.changes.size() >= 1 && st.changes.at(0).conflicted);
    CHECK(!st.changes.at(0).isStaged());
    CHECK(runSteps(GitRepo::resolveConflict(dir, st, st.changes.at(0),
        GitRepo::ConflictSide::Mine)));
    CHECK_EQ(readFile(host), QStringLiteral("{ a = 4; }\n"));
    CHECK_EQ(GitRepo::status(dir).conflictCount(), 0);
    CHECK(runSteps({ GitRepo::continueOperation(dir, QStringLiteral("merge")) }));
    st = GitRepo::status(dir);
    CHECK(st.operation.isEmpty());
    CHECK(GitRepo::log(dir, 1).at(0).isMerge());

    // Another conflict, this time aborted.
    CHECK(runSteps({ GitRepo::switchBranch(dir, QStringLiteral("laptop"), false) }));
    writeFile(host, QStringLiteral("{ a = 5; }\n"));
    commitAll(dir, QStringLiteral("Laptop again"));
    CHECK(runSteps({ GitRepo::switchBranch(dir, QStringLiteral("main"), false) }));
    CHECK(!runSteps({ GitRepo::merge(dir, QStringLiteral("laptop")) }));
    st = GitRepo::status(dir);
    CHECK(runSteps(GitRepo::resolveConflict(dir, st, st.changes.at(0),
        GitRepo::ConflictSide::Theirs)));
    CHECK_EQ(readFile(host), QStringLiteral("{ a = 5; }\n"));
    CHECK(runSteps({ GitRepo::abortOperation(dir, QStringLiteral("merge")) }));
    CHECK(GitRepo::status(dir).operation.isEmpty());
    CHECK_EQ(readFile(host), QStringLiteral("{ a = 4; }\n"));

    // Deleting a merged branch is fine; an unmerged one needs force.
    CHECK(!runSteps({ GitRepo::deleteBranch(dir, QStringLiteral("laptop"), false) }));
    CHECK(runSteps({ GitRepo::deleteBranch(dir, QStringLiteral("laptop"), true) }));
    CHECK_EQ(GitRepo::branches(dir).size(), qsizetype(1));
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    testLexer();
    testImports();
    testPackages();
    testAttributes();
    testOptionDeclarations();
    testAttrSetInsertion();
    testOptionEditing();
    testFlakeHosts();
    testSingleFileProject();
    testFileReferences();
    testDeleteFiles();
    testDeleteKeepsCommentedImports();
    testDeleteDirectoryAndRefusals();
    testRemovePathAsRootGuard();
    testRebuildProgress();
    testGit();

    QTextStream(stdout) << (g_failures == 0 ? "PASS" : "FAIL") << ": " << (g_checks - g_failures)
                        << "/" << g_checks << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
