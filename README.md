# nya
the silliest pacman-compatible package manager written from scratch in C :3

it does **not** wrap pacman. it reads and writes the same databases, package
format, and cache, so pacman can still remove/query/upgrade stuff nya installed.
every operation is native C: database parsing, dependency resolution, downloads,
extraction, scriptlets, hooks, removal. meow.

# compiling
nya now has two flavors: **imperative** (normal package manager) and
**declarative** (lua configs, /nya/decconfig, system migration). the normal build
does not include the declarative bloat.

```
$ make        # imperative build
$ make dec    # declarative build
```

you can also pass `VARIANT=` directly:

```
$ make VARIANT=dec
$ make VARIANT=imp
```

dependencies: `libcurl`, `zlib`, `libzstd`, `liblzma`, a C compiler, and
`pkg-config`. `lua` is only needed for the declarative build. on arch:
`curl zlib zstd xz pkgconf lua`.

you can do this with doas or sudo, ill add doas here

```
$ doas make install
```

`make install` asks whether you want the [i]mperative or [d]eclarative build
(default is imperative if you just press enter).

`makepkg` asks **every fresh run** which flavor to build:

```text
build [i]mperative or [d]eclarative nya? [i]
```

the answer is exported into the fakeroot child so it only asks once per makepkg
run, but it does not cache across runs. next `makepkg` will ask again.

the output is one package, named for the choice:

```text
nya-imperative-6.3.0-1-x86_64.pkg.tar.zst
nya-declarative-6.3.0-1-x86_64.pkg.tar.zst
```

for noninteractive builds, override it:

```sh
$ NYA_VARIANT=imp makepkg
$ NYA_VARIANT=dec makepkg
```

the imperative package does not depend on lua; the declarative one does. they
also `conflicts` with each other, so pacman won’t let both stay installed.
`makepkg -si` installs the variant you chose, so it’s safe to use again.

it installs to `/usr/local/bin/nya`. if you want a different place, use
`DESTDIR` or copy the binary yourself. i won't tell anyone.

source layout: `src/*.c` is shared core, `src/imp/` is the imperative command
layer, and `src/dec/` is the declarative/lua/migration layer. the imperative build
never compiles `src/dec/` and doesn't link lua. :3

# first run
on the first run nya steals the repository layout from `/etc/pacman.conf` and
writes `/nya/nya.conf`. if there is no pacman.conf it writes a default config
and warns you.

```
$ nya search firefox # also generates the config on first use
```

you can re-import the repo/mirror layout any time:

```
$ doas nya --read-paconfig --config /nya/nya.conf
$ nya --read-paconfig /path/to/pacman.conf
```

config discovery order: `--config <path>`, `$NYA_CONF`, `./nya.conf`,
`/nya/nya.conf`. if `/nya/nya.conf` is missing, nya also sniffs the old spots:

- `$XDG_CONFIG_HOME/nya/nya.conf`
- `~/.config/nya/nya.conf`
- `$XDG_CONFIG_DIR/nya/nya.conf`
- each dir in `$XDG_CONFIG_DIRS` + `/nya/nya.conf`
- `/etc/xdg/nya/nya.conf`
- `/etc/nya/nya.conf`
- `/etc/nya.conf`

if it finds one, root nyas migrate it to `/nya/nya.conf`; a normal user just
reads it as a legacy fallback until you run a root command (or `doas nya config`)
so the migration can happen. meow.

# usage
nya speaks pacman and also plain english. both work:

```
$ doas nya install firefox kitty # install, like -S
$ doas nya remove firefox        # remove, like -R
$ doas nya remove -s firefox     # remove + unneeded deps, like -Rs
$ doas nya remove -n firefox     # don't save config files
$ nya search firefox             # search repos, like -Ss
$ nya -Ss '^vim-'
$ nya info firefox               # repo info, like -Si
$ nya -Qi firefox                # installed info
$ nya list                       # installed packages, like -Q
$ nya list --foreign             # not in any repo, like -Qm
$ nya files firefox              # files of an installed package, like -Ql
$ nya check                      # verify installed files, like -Qk
$ nya check --check              # deeper checksum check, like -Qkk
$ nya owns /usr/bin/firefox      # who owns this file, like -Qo
$ doas nya clean                 # remove old cached packages, like -Sc
$ doas nya clean --all           # empty the cache, like -Scc
$ doas nya update                # full upgrade: repos + aur + hosts + flatpak
$ doas nya upgrade               # same thing, different word
$ doas nya -Syu
$ doas nya -U ./myapp.pkg.tar.zst
$ doas nya install https://example.com/myapp.pkg.tar.zst # yes, urls work too
```

apk-ish verbs are also here:

```sh
$ doas nya add firefox           # same as install
$ doas nya del firefox           # same as remove
$ nya fetch firefox              # download package files to ./ (no root needed)
$ nya fetch firefox -o ~/pkgs    # ...or to another dir (--output works too)
$ nya fix                        # check installed files
$ nya audit                      # deeper checksum check
$ nya policy firefox             # same as info
$ nya apk add firefox            # apk namespace version
$ nya apk update                 # refresh databases only, like apk
$ doas nya apk upgrade           # full upgrade
```

`nya update` is still the full upgrade. `nya apk update` is refresh-only.

common options: `--noconfirm`, `--needed`, `--asdeps`, `--overwrite`,
`--root <dir>`, `--dbpath <path>`, `--cachedir <dir>`, `--ignore=pkg`,
`--ignoregroup=grp`, `--config <path>`, `--color`/`--nocolor`, `--verbose`,
`--quiet`, `--user`.

root stuff (`install`, `remove`, `update`, ...) re-runs itself through `sudobin`
when a normal user runs it. default is `sudo`, set `sudobin = doas` in
`[options]` if you're a doas cat.

# where packages come from
by default nya tries repos first, then hosts, then aur, then flatpak (whatever
is enabled in the config). you can reorder that with `PkgOrder`:

```
$ nya --save pkgorder "repos hosts aur flatpak"
$ nya --save pkgorder "repos aur hosts flatpak" # aur before hosts, if you want
```

available sources: `repos`, `hosts`, `aur`, `nix`, `flatpak`. `nix` is mostly
for searching; nix packages are installed by nix itself and are not in the pacman
database.

## aur
enable with `aur = true` in `[options]`.

```
$ nya aur search firefox
$ nya aur info yay
$ doas nya aur install yay
$ doas nya install some-aur-only-name # falls back to hosts then aur
```

the same fallback applies to dependencies: if a dependency isn't in any of the
sync repos, nya looks it up in the AUR and builds it into the same transaction
(only when `aur = true`).

AUR packages are built with `makepkg` (install `base-devel`). nya runs makepkg as
your user, not as root, because makepkg is a diva and will refuse otherwise. the
built `.pkg.tar.zst` is installed through nya itself.

nya checks the Arch compromised AUR package list before building/searching:
`https://md.archlinux.org/s/SxbqukK6IA`. if your package is on it, nya refuses to
install it and yells at you. meow.

## nyas hosts (nya-hosts)
source recipes from a git repo. default is
`https://adachippp.github.io/nya-hosts`, change it with `hostsrepo = <url-or-dir>`.

```
$ doas nya host install mocktail # clone, build, install
$ doas nya host remove mocktail
$ nya host update
```

a recipe looks like this:

```ini
[repo]
https://github.com/komaruworld/mocktail.git

[folder]
mocktail

[instructions]
make build

[binary]
./build/mocktail

[version]
1.0.0

[desc]
Play Roblox on Linux

[app]
./packaging
```

`[repo]` is required. nya clones into `~/.cache/nya/hosts-build/<name>/`, runs
`[instructions]`, and picks an install strategy: project `make install`/CMake
staging, a bundle in `/usr/lib/nya/<name>/` with a symlink in `/usr/bin`, or a
single file in `/usr/bin`. no `[binary]`? it tries to detect one. logos and
`[app]` desktop files get installed too, because pretty apps matter.

## nix
enable with `nix = true`.

```
$ nya nix search firefox
$ nya nix info blender
$ nya nix update
```

nya asks `nix search nixpkgs --json` and prints the matches. installing nix
packages is nix's job; nya is just the search gremlin.

## flatpak
```
$ nya -fp search vlc
$ nya -fp install org.videolan.VLC
$ nya -fp remove org.videolan.VLC
$ nya -fp list
$ nya -fp update
```

these shell out to the `flatpak` CLI. `nya install` and `nya remove` also fall
back to flatpak for app IDs that aren't in any repo/host/AUR, and `nya update`
runs `flatpak update` at the end.

# pacman compatibility
- **local db**: `/var/lib/pacman/local/<name>-<version>/` with `desc`, `files`,
  `mtree`, `install` in the exact pacman format (`%NAME%`, `%VERSION%`,
  `%INSTALLDATE%`, `%REASON%`, `%FILES%`, `%BACKUP%`, ...). pacman can remove,
  query, and check packages installed by nya.
- **sync db**: `/var/lib/pacman/sync/<repo>.db`, gzip/zstd/xz tar archives,
  parsed natively.
- **package format**: `.pkg.tar.zst`, `.pkg.tar.xz`, `.pkg.tar.gz`, plain tar.
  handles `.PKGINFO`, `.MTREE`, `.INSTALL`, symlinks, hardlinks, permissions.
- **cache**: downloads into `/var/cache/pacman/pkg` by default, so pacman and
  nya share the same package files.
- **lifecycle**: provides/soname deps, conflicts/replaces, scriptlets,
  `.pacnew`/`.pacsave`, `HoldPkg`, `IgnorePkg`/`IgnoreGroup`, `NoUpgrade`,
  pre/post transaction hooks, parallel downloads, SHA-256 verification.
- **locking**: same `/var/lib/pacman/db.lck` as pacman. only one gremlin at a
  time.

# declarative mode
nya can also be configured like a tiny nix, but with less pain, more meow, and
actual lua. the config lives at `/nya/config.lua`:

```lua
return {
    packages = {
        "hello",
        "kitty",
    },
}
```

then:

```
$ doas nya apply
$ doas nya rebuild
```

`apply` installs missing packages. `rebuild` does the same and is meant for
rebuilding declared configs (the config-writing part is still a little lazy, so
treat it like apply for now :3). `--prune` removes unlisted packages.

services live in `/nya/services/user.lua` and `/nya/services/system.lua`:

```lua
return {
    "docker.service",
    "sshd.service",
}
```

`nya apply` enables them. per-program configs live in
`/nya/decconfig/*.lua`, `/nya/decconfig/system/*.lua`, or
`/nya/decconfig/user/*.lua`:

```lua
return {
    target = "/etc/example.conf",
    content = [[
example content
]],
}
```

you can also return a list of those tables if you want one file to write several
configs. **mode and ownership are auto-managed**: if the target exists, nya keeps
its current mode/uid/gid; if it does not exist, it uses `0644` and the parent
directory’s owner. `mode`, `uid`, and `gid` are still accepted as optional
overrides if you really want them. old `.nya` declarative files are still read as
a fallback, but new stuff should be `.lua`.

`nya --makeconfig` also does a **safe curated migration** of known system/user
configs into `/nya/decconfig/migrated/`. you can run just the migration without
touching the package list:

```
$ doas nya --migrate-configs
```

it scans `/etc` for things like
`doas.conf`, `sudo.conf`, pacman/mirrorlist, systemd, NetworkManager, pipewire,
X11, modprobe/sysctl, sshd, nginx, docker, fonts, and it scans the **known**
hyprland/niri/sway/i3/waybar/mako/dunst/rofi/fuzzel/kitty/alacritty/foot/
starship/gtk/qt/fish/nvim/git/systemd-user configs. it skips symlinks, binaries,
files over 512 KiB, and preserves the original mode + uid/gid. it does **not**
scan random cache/credential/browser folders.

**review `/nya/decconfig/migrated/` before running `nya rebuild`** — those lua
files can rewrite `/etc/doas.conf`, `/etc/fstab`, sshd config, and your desktop
configs. declarative nya is a chainsaw with a bow on top :3

`nya --makeconf` (or `--makeconfig`) seeds `/nya` from the current system. **not recommended**:
review `/nya/config.lua` before rebuilding, because it can change your system
configuration. `--clean` forces fresh AUR snapshot builds instead of reusing
cached packages.

other world-saving commands:

```
$ doas nya --readpkg          # save installed packages to /nya/world
$ doas nya --remove-unneeded  # remove stuff not in /nya/world
```

# tests
```
$ make test
```

builds fake packages and a fake repo, then exercises refresh/search/info/install/
remove/upgrade/`-U`, deps, scriptlets, `.pacnew`/`.pacsave`, db format,
`--read-paconfig`, hosts, flatpak fallback, hooks, versioned deps, the world
files, and the lua declarative config. no network or root required. if it fails, the cat is sad.

# notes
- lua configs are real lua code, not just data. only run `/nya/config.lua` and
  decconfig files you trust. they can do anything nya can (including root stuff).
- `--needed` and some other flags are parsed but not fully implemented. don't
  trust a flag just because it exists. check the code. please.
- `aurfirst` is legacy and currently does nothing. use `PkgOrder`.
- if you find a bug, fix it and add a test. that's the whole culture.

hire me cloudflare PLEASE.
what more do you want pleaseeee. 🥺
