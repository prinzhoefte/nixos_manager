# nixos-manager

A Qt 6 desktop front end for NixOS configurations. It reads a flake with several
`nixosConfigurations` — or a plain `configuration.nix` — and lets you toggle
modules per host, add and delete module files, search nixpkgs and add packages,
then rebuild, roll back or garbage-collect the system, without leaving the app.

Edits are written back as **minimal in-place changes**. Your indentation,
alignment and `# ── Section ──` comments survive; a diff after adding a package
is one line.

```diff
         google-chrome
         vlc
         libreoffice
+        firefox
     ];
```

## What it does

**Hosts** — pick a host and see its identity (`networking.hostName`,
`system.stateVersion`), every module in the tree with a tick box, and the
feature options your own modules declare with `lib.mkOption`.

Unticking a module **comments its import out** rather than deleting the line, so
nothing is lost and the change reads clearly in `git diff`:

```diff
-        ../../modules/common/networking.nix
+        #../../modules/common/networking.nix
```

Ticking a module that is not imported yet adds it, and it lands in the right
`# ── Section ──` block for its category rather than at the bottom of the list.

Modules the flake adds to *every* host (a shared `modules = [ … ]` inside a
`mkHost` helper, for instance) are shown as such and are not togglable per host.

**New host…** creates `hosts/<name>/default.nix`, optionally copying another
host's imports (section comments and commented-out lines included), writes a
clearly-marked `hardware-configuration.nix` placeholder, and registers the host
in `flake.nix` — matching whatever the neighbouring entries do, right down to
their `=` alignment:

```diff
             wladi-server        = mkHost ./hosts/wladi-server;
+            laptop              = mkHost ./hosts/laptop;
```

**Modules** — browse everything under `modules/`, grouped by category: which
hosts use each one, the packages it installs, the settings it makes and the
options it declares. Creates new modules from a few templates, and deletes them
again.

**Deleting files** — the counterpart to creating them. *Delete…* on the Modules
tab, *Delete host…* on the Hosts tab, and the file tree's context menu (or `Del`)
on the Editor tab all lead to the same confirmation, which is a report rather
than a yes/no box. It lists what is about to go — with a warning when the path
plays a special role, such as a host's entry file — every import in the tree that
points at it, and what will happen to those imports:

- **Remove the import lines** — the default.
- **Comment the import lines out** — the same treatment as unticking a module.
- **Leave them alone** — for when you are about to rewrite them yourself.

Deletion goes to the **trash** by default, so a mistake is recoverable; a plain
delete is one tick away, and is used automatically when the tree lives on a
filesystem without a trash. Selecting a category row on the Modules tab, or
several files in the editor's tree, deletes them in one go, and a host's whole
directory goes with it when you delete a host.

References the app cannot rewrite safely are reported instead of guessed at. A
host registered as `main-pc = mkHost ./hosts/main-pc;` is a binding, not a list
entry, so deleting a host takes its `nixosConfigurations` entry out of
`flake.nix` explicitly, and anything else of that shape is named for you to fix
in the Editor tab.

The rewritten files are saved straight away, since the files themselves are
already gone — untick *Save the configuration files straight away* if you would
rather look at the diff first. On a root-owned tree the removal goes through the
same privilege escalation as saving does, as a visible `rm` in the log pane.

**Packages** — a package manager UI. Searches the same index as
search.nixos.org, so results are instant and carry versions, descriptions,
homepages, licences and the binaries each package provides. Pick any package
list in the tree as the destination and click *Add package*; the attribute is
written with the right prefix for that list's `with` expression. The right-hand
pane lists every package already in the configuration, grouped by file, and can
remove or comment out individual entries.

Results appear as you type, packages the configuration already installs are
marked with a green dot, and results are cached on disk, so repeat searches work
offline.

**Options** — add, edit and remove NixOS options. The left half searches the
NixOS option index — the same data as the *Options* tab on search.nixos.org —
so you can check an option's type, default, example and declaring module before
setting it. Pick the file to write to, give a value, and it is inserted into
that file. The right half lists every option your configuration actually sets,
grouped by file: double-click a value to edit it in place, or remove the binding
entirely. Options your own modules declare with `lib.mkOption` are filtered out
of the list, since those are the module's API rather than a setting.

Values are passed through as-is when they already look like Nix
(`[ "wheel" ]`, `pkgs.foo`, `lib.mkForce 1`), and quoted when they are plainly
a bare string.

**Reviewing before you save** — *Save* first shows every unsaved file with a
diff against what is on disk, so you see exactly what will be written; discard a
single file's changes from there if one is not what you meant. Untick *Show this
before every save* to save straight away; *File ▸ Review unsaved changes…*
(`Ctrl+Shift+D`) and the amber "unsaved files" marker in the header still open
it.

**Editor** — a syntax-highlighted Nix editor over the very same buffers the
other pages edit. Anything the app does not model can still be changed by hand,
and the structured views pick the change up immediately.

**Git** — version control for the configuration itself. Shows the branch, its
upstream and how far ahead or behind you are, and splits the rest over three
tabs:

- **Changes** lists what changed with a coloured diff; stages, unstages,
  discards and commits. *Undo last commit* removes the latest commit but keeps
  its changes staged (with the message put back), and is only offered before
  the commit is pushed.
- **History** lists the commits. Clicking one shows the files it touched and,
  for each, how it differs from the tip of your current branch — or, with the
  toggle, what that commit itself changed. *Revert* adds a commit that undoes
  the selected one, which is safe on pushed history. *File history* narrows the
  list to the commits that touched one file (also reachable from the Changes
  list and the Editor's file tree), and *Restore this version* writes that
  file back as it was, as an ordinary uncommitted change to review.
- **Branches** switches, creates, merges and deletes branches. Picking a remote
  branch creates a local one that tracks it.

Pull fast-forwards when it can; when your branch and the remote have both moved
on it offers to merge them. A merge, revert or pull that stops on conflicts
shows a banner with *Finish* and *Abort*, and each conflicted file can be
resolved with *Keep mine*, *Take theirs*, or by editing it and choosing *Mark
resolved* (which warns if conflict markers are still in the file). Whenever git
rewrites files — switching, merging, reverting, restoring — the open project is
re-read so no page shows stale text.

If the tree is not a repository yet, the tab offers to create one — on branch
`main`, with a `.gitignore` covering `result`, `result-*` and the usual editor
leftovers — and commits nothing until you ask. Unsaved editor buffers are
flushed before staging or committing, so a commit never silently omits an edit
you just made.

Every git command runs through the same log pane as everything else, so you can
always see exactly what was executed.

**System** — `nixos-rebuild switch/boot/test/dry-activate/dry-build/build` with
live streaming output, a progress bar (how many of the planned downloads and
builds have started, then activation; also shown in the command-output pane)
and a cancel button; the system generation list with
rollback and deletion; flake inputs with their locked revisions and per-input
updates; and a cleanup panel that does what `nix-env --delete-generations old &&
nix-collect-garbage -d` does, with a dry-run mode and an optional store
optimise pass.

The output pane always starts docked at the bottom, whatever state it was left
in. Dragging a floating dock back onto the window is something Wayland does not
let Qt do reliably, so *View ▸ Dock command output* reattaches it without a
drag, and *View ▸ Reset window layout* puts everything back if the layout ever
gets into a state you cannot click your way out of.

**Deploying to other machines** — the rebuild card takes a *Deploy to* host
(`--target-host`) and a *Build on* host (`--build-host`), remembered per host in
the flake. A deploy activates over SSH, so nothing runs as root locally; SSH
has to log in without a prompt (a key or an agent), and *Use sudo on the target*
needs passwordless sudo there.

**Check and preview** — *Check configuration* evaluates every host without
building it and runs statix, deadnix and `nixfmt --check` over the tree. The
findings land in a list — errors, warnings and formatting — and double-clicking
one opens the file in the Editor at that line. Evaluation errors point into the
store copy of a flake; they are mapped back to your files. A linter that is not
installed runs through `nix run nixpkgs#…`. *Preview changes* builds the chosen
host without activating it and lists the package versions that would change
against the running system. *Compare* on the generation list does the same for
one generation against the running system, or for two against each other.
Both use [nvd](https://git.sr.ht/~khumba/nvd) when it is installed and
`nix store diff-closures` otherwise.

**Monitoring** — a live view of the machine the app runs on: CPU, memory and
swap, network throughput and GPU load (NVIDIA through `nvidia-smi`, AMD and
Intel through sysfs) as tiles with a three-minute trend; every CPU thread;
temperatures and battery; drive usage per filesystem; the busiest processes by
CPU or memory; and how many services are running or failed, with a link to the
Services tab. Sampling only runs while the tab is open.

**Services** — every systemd service, system-wide or your own user services,
failed ones first: its state, how long it has been up (or since when it has been
stopped or failed), whether it starts at boot, and its memory. Selecting one
shows its main PID, CPU time, tasks, restart count, unit file and why it
failed, with *Start*, *Stop*, *Restart* and *Reload*; system services go
through the usual password prompt, user services need none. Next to it is the
unit's journal: the last 100 to 10,000 lines, all messages or only warnings or
errors, this boot or all of them, and *Follow live* to watch new lines arrive.
*Find in configuration* opens the `services.<name>` or `systemd.services.<name>`
setting for the service in the Editor. The list refreshes every five seconds
while the tab is open.

**Theme** — pick how the app looks from a gallery of built-in themes (System,
which follows your desktop's light or dark setting, JR-IT Light and Dark, Mint,
Solarized Light, Nord, Gruvbox Dark, Graphite and Crimson); a click applies one at once.
Or make your own: every colour the app uses — surfaces, text, accent, borders,
selection, status and tooltips — has a colour picker and a hex field, and a
live preview shows the draft before you *Save theme*. Your themes are listed
under the built-in ones and can be exported to a JSON file and imported again,
to share them or move them to another machine.

Every privileged command is shown in full before it runs. Escalation uses
**sudo** by default: the app asks for your password once per batch, hands it
straight to `sudo -v` and forgets it, then runs each command with `sudo -n`
against the timestamp sudo just cached. The password never reaches a command
line or the log. `pkexec` is available instead under *Tools ▸ Settings* if you
would rather go through your desktop's polkit agent.

## Look and feel

The interface follows the **JR-IT Services** corporate design: Manrope, the
blue scale from ink `#042C53` through primary `#0C447C` to accent `#378ADD`,
and amber `#F4A93C` used only where something wants your attention — the
unsaved-changes marker, a module that is present but commented out, and the
currently active system generation. Roughly the 70 / 20 / 10 blue / neutral /
accent split the guide asks for.

`Ctrl+1` … `Ctrl+9` jump between the tabs.

Both a light and a dark variant ship; the app follows your desktop on first
start and *View ▸ Toggle light / dark theme* (`Ctrl+Shift+T`) switches, with the
choice remembered.

The brand mark is real artwork, rendered from `share/icons/org.nixos.manager.svg`
rather than reimplemented in painting code. To use a different file, either drop
it in as `share/icons/logo.svg` (or `logo.png`) and rebuild, or point
`NIXOS_MANAGER_LOGO` at it — no rebuild needed:

```sh
NIXOS_MANAGER_LOGO=~/brand/jr-it.png nixos-manager
```

The tab and button icons, the check marks and the chevrons *are* drawn at
runtime with `QPainter`, so they follow the palette and the app needs no
installed icon theme.

Manrope is not bundled. If it is not installed the app falls back to Inter,
Cantarell or your system sans and still looks consistent; the NixOS module
installs it for you (see `installBrandFont` below).

## Installing

### Try it without installing

```sh
nix run github:prinzhoefte/nixos_manager -- /etc/nixos
```

### Add it to an existing NixOS configuration

Add the flake as an input and enable the module:

```nix
{
  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs/nixos-unstable";
    nixos-manager.url = "github:prinzhoefte/nixos_manager";
    # Optional: build against the same nixpkgs as the rest of your system.
    nixos-manager.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs = { self, nixpkgs, nixos-manager, ... }@inputs: {
    nixosConfigurations.my-host = nixpkgs.lib.nixosSystem {
      specialArgs = { inherit inputs; };
      modules = [
        ./hosts/my-host
        nixos-manager.nixosModules.default
        {
          programs.nixos-manager = {
            enable = true;
            # Where the app opens by default. Point it at a checkout you own
            # rather than a root-owned /etc/nixos and it will never have to ask
            # for a password just to save a file.
            configPath = "/home/justin/nixos";
          };
        }
      ];
    };
  };
}
```

Module options:

| Option | Default | Meaning |
| --- | --- | --- |
| `programs.nixos-manager.enable` | `false` | Install the app. |
| `programs.nixos-manager.package` | this flake's build | Override the package. |
| `programs.nixos-manager.configPath` | `null` | Sets `NIXOS_MANAGER_CONFIG`. |
| `programs.nixos-manager.installPolkitAgent` | `true` | Enables `security.polkit`, which `pkexec` needs. |
| `programs.nixos-manager.installBrandFont` | `true` | Adds Manrope to `fonts.packages` (only that family, not all of google-fonts). |
| `programs.nixos-manager.logo` | `null` | A PNG or SVG to use as the app mark; sets `NIXOS_MANAGER_LOGO`. |

### Without flakes, on a plain configuration.nix

You do not need flakes. `nix/package.nix` is an ordinary `callPackage`
derivation, so this drops straight into `/etc/nixos/configuration.nix`:

```nix
{ config, pkgs, ... }:

let
  nixos-manager-src = builtins.fetchTarball {
    url = "https://github.com/prinzhoefte/nixos_manager/archive/main.tar.gz";
    # nix-prefetch-url --unpack <that url>  →  paste the hash here
    sha256 = "0000000000000000000000000000000000000000000000000000000000000000";
  };
  nixos-manager = pkgs.callPackage "${nixos-manager-src}/nix/package.nix" { };
in
{
  environment.systemPackages = [ nixos-manager ];

  # pkexec needs polkit, or the rebuild and cleanup actions cannot escalate
  security.polkit.enable = true;

  # optional: the brand typeface, Manrope only rather than all of google-fonts
  fonts.packages = [ (pkgs.google-fonts.override { fonts = [ "Manrope" ]; }) ];

  # optional: the tree the app opens by default
  environment.sessionVariables.NIXOS_MANAGER_CONFIG = "/etc/nixos";
}
```

Omitting `sha256` works but makes the fetch non-reproducible and re-downloads
hourly.

The NixOS module can be used without flakes too, but it takes the flake's `self`
as its first argument, so you would have to hand it a stub. The four lines above
do the same job more plainly.

### As an overlay

```nix
nixpkgs.overlays = [ nixos-manager.overlays.default ];
environment.systemPackages = [ pkgs.nixos-manager ];
```

## Running it

```
nixos-manager [<directory containing flake.nix or configuration.nix>]
```

Without an argument it opens, in order: `$NIXOS_MANAGER_CONFIG`, the last tree
you used, then `/etc/nixos`.

### A note on file permissions

If your configuration lives in `/etc/nixos` it is owned by root, and saving
needs elevation. The app notices, offers to write the files through `pkexec`,
and shows you the exact `install` commands it runs. Keeping the tree in your
home directory and pointing `nixos-rebuild --flake` at it avoids the prompt
entirely.

## Building from source

On NixOS, either entry point gives you the same toolchain:

```sh
nix-shell              # shell.nix, uses your <nixpkgs> channel
nix develop            # the flake devShell, uses the pinned nixpkgs
```

Both put Qt 6, CMake, Ninja, clangd and gdb on `PATH`, and point `QT_PLUGIN_PATH`
at Qt's plugins so `./build/nixos-manager` runs straight out of the build tree
without `wrapQtAppsHook`. Then:

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/nixos-manager /etc/nixos
```

`nix-shell --arg withFonts false` skips pulling in Manrope if you would rather
not build it.

Requirements: Qt 6.4 or newer (`QtWidgets`, `QtNetwork`), CMake 3.21, a C++17
compiler.

Run the test suite with:

```sh
ctest --test-dir build --output-on-failure
```

## How the editing works

The interesting part is `src/core`, which has no UI dependency:

| File | Responsibility |
| --- | --- |
| `NixLexer.{h,cpp}` | Tokenizes Nix. Handles `''…''` strings, `${…}` interpolation (including nested strings and braces), path literals versus the `/` and `//` operators, and both comment forms. Strings come out as single tokens, so scanning for brackets never trips over their contents. |
| `NixFile.{h,cpp}` | Walks the token stream keeping an attribute-path prefix stack, so `users.users.justin.description` is found whether it is written flat or nested. Recurses through `lib.mkIf` / `lib.mkMerge` wrappers and `let … in` preludes, records `lib.mkOption` declarations with their type, default and description, and captures the exact byte range of every import, list entry, attribute set and value. Mutations are range replacements on the original text. |
| `ConfigProject.{h,cpp}` | Discovers hosts from `nixosConfigurations`, resolves each one's entry file, catalogues modules by category, reads flake inputs and the nixpkgs channel, and owns the shared file buffers. Also finds every reference to a file — import lists, module lists and plain bindings alike — and deletes files, rewriting those references first. |
| `PackageSearch.{h,cpp}` | Queries the search.nixos.org Elasticsearch index — packages and NixOS options — with an on-disk cache. Probes the index schema generation and remembers what answered, so an upstream bump does not break the app. |
| `CommandRunner.{h,cpp}` | Sequences external commands, merges their output, handles privilege escalation and cancellation. |
| `SystemOps.{h,cpp}` | Builds the argument lists for rebuilds (local or deployed over SSH), checks, closure comparisons, flake updates and cleanup, and parses what the checks report. Reads system generations straight out of `/nix/var/nix/profiles`, so it needs no `nix` on PATH and no particular locale; `nix-env` is only a fallback. |
| `GitRepo.{h,cpp}` | Parses `git status --porcelain=v2` (including paused merges, reverts and rebases), diffs, log, per-commit file lists and branches; builds the steps for staging, committing, syncing, branching, reverting and resolving conflicts. Read-only queries are synchronous, everything that writes goes through CommandRunner. |
| `SystemMonitor.{h,cpp}` | Reads CPU, memory, network, GPUs, sensors, batteries and processes from `/proc` and `/sys`, and parses `systemctl` and `nvidia-smi` output, for the Monitoring tab. |
| `RebuildProgress.{h,cpp}` | Estimates rebuild progress from nixos-rebuild's output: the "these N derivations will be built / paths will be fetched" plan, counted against the `building '…'` and `copying path '…'` lines that follow, then activation. |

And on the UI side, `src/ui/Theme.{h,cpp}` holds the whole visual system: the
two palettes, the generated stylesheet, a `QProxyStyle` that paints check marks
and radio buttons in brand colours, and the runtime-painted logo and icon set.

Because mutation is range-based rather than print-based, the app never
reformats a file it did not need to touch.

## Configuration

| Environment variable | Purpose |
| --- | --- |
| `NIXOS_MANAGER_CONFIG` | Default configuration tree. |
| `NIXOS_MANAGER_SEARCH_URL` | Alternative package index endpoint (default `https://search.nixos.org/backend`). |
| `NIXOS_MANAGER_SEARCH_USER` / `_PASSWORD` | Credentials for that endpoint. |
| `NIXOS_MANAGER_LOGO` | PNG or SVG to use as the application mark. |

Settings (theme, privilege helper, cache lifetime, recent trees, window layout)
live in `~/.config/nixos-manager/nixos-manager.conf`.

## Limitations

- The parser understands the shapes real NixOS configurations use, not the whole
  Nix language. Anything it cannot model is left alone and stays editable in the
  Editor tab — it is never silently rewritten.
- Package search shows what nixpkgs' index knows, which tracks the channel your
  flake pins but is not evaluated against your exact locked revision.
- Deploying over SSH needs a login that does not prompt; the app has no
  terminal to type an SSH or remote sudo password into. *Preview changes*
  compares with the system running here, not on the deploy target.
- The Monitoring and Services tabs show the machine the app runs on, not
  deploy targets. Starting or stopping a service lasts until the next boot or
  rebuild; whether it runs at all belongs in the configuration.
- *Find in configuration* matches the option by the unit's name, so a service
  whose option is named differently (`sshd` is `services.openssh`) is not found.
- Deleting a file rewrites the imports that point at it, but only where they are
  list entries. A path used inside a larger expression is reported and left for
  you; nothing tries to guess what the expression around it should become.
- Renaming and moving files is not implemented yet — create, delete and the
  Editor tab are the file-level operations the app offers.
- A new host's `hardware-configuration.nix` is a placeholder. Only
  `nixos-generate-config` on the target machine can produce the real one.
- Git operations run as your user. On a root-owned tree git will refuse with
  "dubious ownership"; the Git tab detects that and offers to mark the
  directory trusted, but committing still needs write access.

## Licence

MIT.
