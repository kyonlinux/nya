// config.c — reads /nya/nya.conf and pretends to be pacman.conf.
// [options] are global, [repo] sections are mirrors, Include is recursion. meow.

#include "nya.h"
#include <pwd.h>

#define hmm 3600 // one hour, in cat units

void repo_free(repo *r) {
	int i;
	if (!r) return;
	for (i = 0; i < r->servers.n; i++) free(r->servers.v[i]);
	free(r->servers.v);
	free(r->name);
	free(r);
}

void free_config_thing(config *c) {
	int i;
	if (!c) return;
	free(c->path);
	free(c->rootdir);
	free(c->dbpath);
	free(c->logfile);
	free(c->arch);
	free(c->nyacache);
	free(c->nixchannel);
	free(c->aurbase);
	free(c->sudobin);
	free(c->hostsrepo);
	meow_list_free(&c->cachedirs);
	meow_list_free(&c->holdpkg);
	meow_list_free(&c->ignorepkg);
	meow_list_free(&c->ignoregrp);
	meow_list_free(&c->siglevel);
	meow_list_free(&c->noupgrade);
	meow_list_free(&c->pkgorder);
	for (i = 0; i < c->nrepos; i++) repo_free(c->repos[i]);
	free(c->repos);
	free(c);
}

config *new_config_thing(void) {
	config *c = gimme_zeroed_mem(1, sizeof *c);
	c->rootdir = dupe_string("/");
	c->dbpath = dupe_string("/var/lib/pacman");
	c->logfile = dupe_string("/var/log/nya.log");
	c->arch = dupe_string("auto");
	c->nyacache = dupe_string("/var/cache/nya");
	meow_list_add(&c->cachedirs, "/var/cache/pacman/pkg");
	c->nixchannel = dupe_string("nixpkgs-unstable");
	c->aurbase = dupe_string("https://aur.archlinux.org");
	c->sudobin = dupe_string("sudo");
	c->hostsrepo = dupe_string("https://adachippp.github.io/nya-hosts");
	c->parallel = 5;
	c->refreshage = 6 * hmm;
	c->color = 1;
	c->searchaur = c->searchnix = c->searchflatpak = c->searchhost = -1;
	meow_list_add(&c->pkgorder, "repos");
	meow_list_add(&c->pkgorder, "hosts");
	meow_list_add(&c->pkgorder, "aur");
	meow_list_add(&c->pkgorder, "flatpak");
	return c;
}

static repo *find_config_repo(config *c, const char *name) {
	int i;
	for (i = 0; i < c->nrepos; i++) {
		if (strcmp(c->repos[i]->name, name) == 0) return c->repos[i];
	}
	return NULL;
}

repo *find_repo(config *c, const char *name) {
	return find_config_repo(c, name);
}

static void add_config_repo(config *c, const char *name) {
	if (find_config_repo(c, name)) return;
	c->repos = grow_mem(c->repos, (c->nrepos + 1) * sizeof(repo *));
	repo *r = gimme_zeroed_mem(1, sizeof *r);
	r->name = dupe_string(name);
	c->repos[c->nrepos++] = r;
}

static void cfg_add_str(meow_list *s, const char *val) {
	meow_list tmp;
	memset(&tmp, 0, sizeof tmp);
	meow_list_split_ws(val, &tmp);
	int i;
	for (i = 0; i < tmp.n; i++) {
		if (!meow_list_has(s, tmp.v[i])) meow_list_add(s, tmp.v[i]);
	}
	meow_list_free(&tmp);
}static void apply_config_key(config *c, repo *r, const char *key, const char *val) {
	if (!r) {
		if (same_ignoring_case(key, "RootDir")) {
			free(c->rootdir);
			c->rootdir = dupe_string(val);
		} else if (same_ignoring_case(key, "DBPath")) {
			free(c->dbpath);
			c->dbpath = dupe_string(val);
		} else if (same_ignoring_case(key, "LogFile")) {
			free(c->logfile);
			c->logfile = dupe_string(val);
		} else if (same_ignoring_case(key, "CacheDir")) {
			if (!meow_list_has(&c->cachedirs, val)) meow_list_add(&c->cachedirs, val);
		} else if (same_ignoring_case(key, "Architecture")) {
			free(c->arch);
			c->arch = dupe_string(val);
		} else if (same_ignoring_case(key, "HoldPkg") || same_ignoring_case(key, "IgnorePkg") || same_ignoring_case(key, "IgnoreGroup") ||
		           same_ignoring_case(key, "NoUpgrade") || same_ignoring_case(key, "SigLevel")) {
			meow_list *dst = NULL;
			if (same_ignoring_case(key, "HoldPkg")) dst = &c->holdpkg;
			else if (same_ignoring_case(key, "IgnorePkg")) dst = &c->ignorepkg;
			else if (same_ignoring_case(key, "IgnoreGroup")) dst = &c->ignoregrp;
			else if (same_ignoring_case(key, "NoUpgrade")) dst = &c->noupgrade;
			else dst = &c->siglevel;
			cfg_add_str(dst, val);
		} else if (same_ignoring_case(key, "ParallelDownloads")) {
			c->parallel = atoi(val);
		} else if (same_ignoring_case(key, "RefreshAge")) {
			c->refreshage = atol(val);
		} else if (same_ignoring_case(key, "aur")) {
			c->aur = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "nix")) {
			c->nix = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "declarative") || same_ignoring_case(key, "declarativebuild") ||
		           same_ignoring_case(key, "declarative-build") || same_ignoring_case(key, "decl")) {
			c->declarative = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0 || *val == '\0';
		} else if (same_ignoring_case(key, "searchaur")) {
			c->searchaur = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "searchnix")) {
			c->searchnix = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "searchflatpak")) {
			c->searchflatpak = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "searchhost")) {
			c->searchhost = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "aurfirst")) {
			c->aurfirst = same_ignoring_case(val, "true") || same_ignoring_case(val, "yes") || atoi(val) > 0;
		} else if (same_ignoring_case(key, "NixChannel")) {
			free(c->nixchannel);
			c->nixchannel = dupe_string(val);
		} else if (same_ignoring_case(key, "AurBase")) {
			free(c->aurbase);
			c->aurbase = dupe_string(val);
		} else if (same_ignoring_case(key, "sudobin")) {
			free(c->sudobin);
			c->sudobin = dupe_string(val);
		} else if (same_ignoring_case(key, "hostsrepo")) {
			free(c->hostsrepo);
			c->hostsrepo = dupe_string(val);
		} else if (same_ignoring_case(key, "NyaCacheDir")) {
			free(c->nyacache);
			c->nyacache = dupe_string(val);
		} else if (same_ignoring_case(key, "PkgOrder")) {
			meow_list_free(&c->pkgorder);
			memset(&c->pkgorder, 0, sizeof c->pkgorder);
			cfg_add_str(&c->pkgorder, val);
		}
	} else if (same_ignoring_case(key, "Server")) {
		if (!meow_list_has(&r->servers, val)) meow_list_add(&r->servers, val);
	}
}

static void apply_config_flag(config *c, repo *r, const char *name) {
	if (r) return;
	if (same_ignoring_case(name, "Color")) c->color = 1;
	else if (same_ignoring_case(name, "NoColor")) c->color = 0;
	else if (same_ignoring_case(name, "VerbosePkgLists")) c->verbosepkglists = 1;
	else if (same_ignoring_case(name, "CheckSpace")) {
	} else if (same_ignoring_case(name, "ILoveCandy")) {
	} else if (same_ignoring_case(name, "declarative") || same_ignoring_case(name, "declarativebuild") ||
	           same_ignoring_case(name, "declarative-build") || same_ignoring_case(name, "decl")) {
		c->declarative = 1;
	}
}

// [options] is global. [repo] is a repo. Include is recursion. pacman would be proud.
static int parse_config_thing(config *c, const char *path, int depth, repo *cur) {
	if (depth > 8) {
		error("config include depth exceeded at %s", path);
		return -1;
	}
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[4096];
	while (fgets(line, sizeof line, f)) {
		char *s = trim_whiskers(line);
		if (*s == '\0') continue;
		if (*s == '#') continue;
		if (*s == '[') {
			char *end = strchr(s, ']');
			if (!end) continue;
			*end = '\0';
			char *name = trim_whiskers(s + 1);
			if (same_ignoring_case(name, "options")) {
				cur = NULL;
			} else {
				add_config_repo(c, name);
				cur = find_config_repo(c, name);
			}
			continue;
		}
		char *eq = strchr(s, '=');
		if (eq) {
			*eq = '\0';
			char *key = trim_whiskers(s);
			char *val = trim_whiskers(eq + 1);
			if (same_ignoring_case(key, "Include")) {
				char inc[4096];
				if (val[0] == '/') snprintf(inc, sizeof inc, "%s", val);
				else {
					const char *slash = strrchr(path, '/');
					if (slash) {
						size_t dirlen = slash - path;
						snprintf(inc, sizeof inc, "%.*s/%s", (int)dirlen, path, val);
					} else snprintf(inc, sizeof inc, "%s", val);
				}
				parse_config_thing(c, inc, depth + 1, cur);
				continue;
			}
			apply_config_key(c, cur, key, val);
		} else {
			apply_config_flag(c, cur, s);
		}
	}
	fclose(f);
	return 0;
}

int figure_out_arch(config *c) {
	char buf[256];
	meow_list ws;
	memset(&ws, 0, sizeof ws);
	meow_list_split_ws(c->arch, &ws);
	if (ws.n == 0) {
		meow_list_free(&ws);
		return -1;
	}
	const char *a = ws.v[0];
	if (same_ignoring_case(a, "auto")) {
		FILE *p = fopen("/proc/sys/kernel/arch", "r");
		if (p) {
			if (fgets(buf, sizeof buf, p)) {
				trim_whiskers(buf);
				if (same_ignoring_case(buf, "x86_64")) snprintf(buf, sizeof buf, "x86_64");
				else if (same_ignoring_case(buf, "i386") || same_ignoring_case(buf, "i486") || same_ignoring_case(buf, "i586") || same_ignoring_case(buf, "i686"))
					snprintf(buf, sizeof buf, "i686");
				else if (same_ignoring_case(buf, "aarch64")) snprintf(buf, sizeof buf, "aarch64");
				else if (same_ignoring_case(buf, "armv6l")) snprintf(buf, sizeof buf, "armv6h");
				else if (same_ignoring_case(buf, "armv7l")) snprintf(buf, sizeof buf, "armv7h");
				else if (same_ignoring_case(buf, "ppc64le")) snprintf(buf, sizeof buf, "ppc64le");
				else if (same_ignoring_case(buf, "riscv64")) snprintf(buf, sizeof buf, "riscv64");
				else if (same_ignoring_case(buf, "loongarch64")) snprintf(buf, sizeof buf, "loongarch64");
				else if (same_ignoring_case(buf, "s390x")) snprintf(buf, sizeof buf, "s390x");
			}
			fclose(p);
		} else {
			snprintf(buf, sizeof buf, "x86_64");
		}
		free(c->arch);
		c->arch = dupe_string(buf);
	} else {
		free(c->arch);
		c->arch = dupe_string(a);
	}
	meow_list_free(&ws);
	return 0;
}

static char *replace_server_vars(const char *s, const char *repo, const char *arch) {
	char out[4096];
	size_t o = 0;
	const char *p = s;
	while (*p && o + 1 < sizeof out) {
		if (*p == '$') {
			if (strncmp(p, "$repo", 5) == 0) {
				o += snprintf(out + o, sizeof out - o, "%s", repo);
				p += 5;
				continue;
			}
			if (strncmp(p, "$arch", 5) == 0) {
				o += snprintf(out + o, sizeof out - o, "%s", arch);
				p += 5;
				continue;
			}
		}
		out[o++] = *p++;
	}
	out[o] = '\0';
	return dupe_string(out);
}

static void finish_config_thing(config *c) {
	int i;
	for (i = 0; i < c->nrepos; i++) {
		repo *r = c->repos[i];
		meow_list resolved;
		memset(&resolved, 0, sizeof resolved);
		int j;
		for (j = 0; j < r->servers.n; j++) {
			meow_list_add_own(&resolved, replace_server_vars(r->servers.v[j], r->name, c->arch));
		}
		meow_list_free(&r->servers);
		r->servers = resolved;
	}
}

config *load_config_thing(const char *path, int *generated) {
	config *c = new_config_thing();
	if (generated) *generated = 0;
	if (!path) path = "/etc/nya.conf";
	c->path = dupe_string(path);
	if (path[0] == '/') {
		char parent[4096];
		snprintf(parent, sizeof parent, "%s", path);
		char *slash = strrchr(parent, '/');
		if (slash) { *slash = '\0'; make_dirs_go_brrr(parent, 0755); }
	}
	if (is_a_file(path)) {
		if (parse_config_thing(c, path, 0, NULL) != 0) {
			error("could not read config file %s", path);
			free_config_thing(c);
			return NULL;
		}
	} else {
		config *pac = new_config_thing();
		if (steal_pacman_config(pac, "/etc/pacman.conf") == 0) {
			dump_config_thing(path, pac, 1);
			if (generated) *generated = 1;
			msg("%sgenerated %s from /etc/pacman.conf%s", col_green(), path, col_reset());
		} else {
			dump_config_thing(path, pac, 1);
			if (generated) *generated = 1;
			warn("no /etc/pacman.conf found; wrote default config to %s", path);
		}
		free_config_thing(pac);
		parse_config_thing(c, path, 0, NULL);
	}
	figure_out_arch(c);
	if (c->cachedirs.n == 0) meow_list_add(&c->cachedirs, "/var/cache/pacman/pkg");
	finish_config_thing(c);
	return c;
}

static int config_try_dir(const char *base, char *out, size_t n) {
	if (!base || !*base) return 0;
	snprintf(out, n, "%s/nya/nya.conf", base);
	return is_a_file(out);
}

static int config_find_legacy(char *out, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	const char *xdg_one = getenv("XDG_CONFIG_DIR");
	const char *xdg_dirs = getenv("XDG_CONFIG_DIRS");
	const char *user = who_asked_for_this();
	struct passwd *pw = user ? getpwnam(user) : NULL;
	const char *user_home = (pw && pw->pw_dir && *pw->pw_dir) ? pw->pw_dir : NULL;

	if (xdg && *xdg && config_try_dir(xdg, out, n)) return 1;
	if (home && *home) {
		char cfg[4096];
		snprintf(cfg, sizeof cfg, "%s/.config", home);
		if (config_try_dir(cfg, out, n)) return 1;
	}
	if (xdg_one && *xdg_one && config_try_dir(xdg_one, out, n)) return 1;
	if (xdg_dirs && *xdg_dirs) {
		char *copy = dupe_string(xdg_dirs);
		char *save = NULL;
		char *dir;
		for (dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
			if (config_try_dir(dir, out, n)) {
				free(copy);
				return 1;
			}
		}
		free(copy);
	}
	if (user_home) {
		char cfg[4096];
		snprintf(cfg, sizeof cfg, "%s/.config", user_home);
		if (config_try_dir(cfg, out, n)) return 1;
	}
	if (is_a_file("/etc/xdg/nya/nya.conf")) {
		snprintf(out, n, "%s", "/etc/xdg/nya/nya.conf");
		return 1;
	}
	if (is_a_file("/etc/nya/nya.conf")) {
		snprintf(out, n, "%s", "/etc/nya/nya.conf");
		return 1;
	}
	if (is_a_file("/etc/nya.conf")) {
		snprintf(out, n, "%s", "/etc/nya.conf");
		return 1;
	}
	return 0;
}

static int config_migrate_legacy(void) {
	if (is_a_file("/nya/nya.conf")) return 0;
	char legacy[4096];
	if (!config_find_legacy(legacy, sizeof legacy)) return 0;
	if (geteuid() != 0) return -1;
	make_dirs_go_brrr("/nya", 0755);
	long len = 0;
	char *data = slurp_file(legacy, &len);
	if (!data) {
		warn("could not read legacy config %s", legacy);
		return -1;
	}
	if (spit_file("/nya/nya.conf", data, len, 0644) != 0) {
		free(data);
		warn("could not migrate legacy config %s", legacy);
		return -1;
	}
	free(data);
	info("migrated legacy config %s -> /nya/nya.conf", legacy);
	return 1;
}

config *find_config_thing(void) {
	const char *env = getenv("NYA_CONF");
	if (env && *env) {
		return load_config_thing(env, NULL);
	}
	if (is_a_file("./nya.conf")) {
		return load_config_thing("./nya.conf", NULL);
	}
	if (!is_a_file("/nya/nya.conf")) {
		int migrated = config_migrate_legacy();
		if (migrated > 0) return load_config_thing("/nya/nya.conf", NULL);
		char legacy[4096];
		if (config_find_legacy(legacy, sizeof legacy)) {
			info("using legacy config %s (run as root to migrate)", legacy);
			return load_config_thing(legacy, NULL);
		}
	}
	return load_config_thing("/nya/nya.conf", NULL);
}

// --root /tmp/foo turns /var/lib/pacman into /tmp/foo/var/lib/pacman.
// DANGER: static buffer, copy it if you keep it. :3
const char *rooted_path(const config *c, const char *path) {
	static __thread char buf[4096];
	if (!path) return NULL;
	if (strcmp(c->rootdir, "/") == 0) return path;
	if (begins_with(path, c->rootdir) && c->rootdir[1] != '\0') {
		snprintf(buf, sizeof buf, "%s", path);
		return buf;
	}
	if (path[0] == '/' && c->rootdir[1] == '\0') {
		snprintf(buf, sizeof buf, "%s", path);
		return buf;
	}
	snprintf(buf, sizeof buf, "%s/%s", c->rootdir, path[0] == '/' ? path + 1 : path);
	return buf;
}

static void write_config_options(FILE *f, config *c, int from_pac) {
	int i;
	fprintf(f, "[options]\n");
	fprintf(f, "RootDir = %s\n", c->rootdir);
	fprintf(f, "DBPath = %s\n", c->dbpath);
	for (i = 0; i < c->cachedirs.n; i++) fprintf(f, "CacheDir = %s\n", c->cachedirs.v[i]);
	if (c->logfile && *c->logfile) fprintf(f, "LogFile = %s\n", c->logfile);
	fprintf(f, "Architecture = %s\n", c->arch);
	if (c->siglevel.n) {
		fprintf(f, "SigLevel =");
		for (i = 0; i < c->siglevel.n; i++) fprintf(f, " %s", c->siglevel.v[i]);
		fprintf(f, "\n");
	}
	if (c->holdpkg.n) {
		fprintf(f, "HoldPkg =");
		for (i = 0; i < c->holdpkg.n; i++) fprintf(f, " %s", c->holdpkg.v[i]);
		fprintf(f, "\n");
	}
	if (c->ignorepkg.n) {
		fprintf(f, "IgnorePkg =");
		for (i = 0; i < c->ignorepkg.n; i++) fprintf(f, " %s", c->ignorepkg.v[i]);
		fprintf(f, "\n");
	}
	if (c->ignoregrp.n) {
		fprintf(f, "IgnoreGroup =");
		for (i = 0; i < c->ignoregrp.n; i++) fprintf(f, " %s", c->ignoregrp.v[i]);
		fprintf(f, "\n");
	}
	if (c->noupgrade.n) {
		fprintf(f, "NoUpgrade =");
		for (i = 0; i < c->noupgrade.n; i++) fprintf(f, " %s", c->noupgrade.v[i]);
		fprintf(f, "\n");
	}
	fprintf(f, "ParallelDownloads = %d\n", c->parallel);
	if (c->refreshage > 0) fprintf(f, "RefreshAge = %ld\n", c->refreshage);
	fprintf(f, "Color\n");
	if (c->verbosepkglists) fprintf(f, "VerbosePkgLists\n");
	fprintf(f, "NyaCacheDir = %s\n", c->nyacache);
	fprintf(f, "NixChannel = %s\n", c->nixchannel);
	fprintf(f, "AurBase = %s\n", c->aurbase);
	if (c->aur) fprintf(f, "aur = true\n"); else fprintf(f, "#aur = true\n");
	if (c->nix) fprintf(f, "nix = true\n"); else fprintf(f, "#nix = true\n");
	if (c->searchaur >= 0) fprintf(f, "searchaur = %s\n", c->searchaur ? "true" : "false"); else fprintf(f, "#searchaur = true\n");
	if (c->searchnix >= 0) fprintf(f, "searchnix = %s\n", c->searchnix ? "true" : "false"); else fprintf(f, "#searchnix = true\n");
	if (c->searchflatpak >= 0) fprintf(f, "searchflatpak = %s\n", c->searchflatpak ? "true" : "false"); else fprintf(f, "#searchflatpak = true\n");
	if (c->searchhost >= 0) fprintf(f, "searchhost = %s\n", c->searchhost ? "true" : "false"); else fprintf(f, "#searchhost = true\n");
	fprintf(f, "sudobin = %s\n", c->sudobin ? c->sudobin : "sudo");
	fprintf(f, "hostsrepo = %s\n", c->hostsrepo ? c->hostsrepo : "https://adachippp.github.io/nya-hosts");
	if (c->aurfirst) fprintf(f, "aurfirst = true\n"); else fprintf(f, "#aurfirst = true\n");
	if (c->declarative) fprintf(f, "declarative = true\n"); else fprintf(f, "#declarative = true\n");
	if (c->pkgorder.n > 0) {
		fprintf(f, "PkgOrder =");
		for (i = 0; i < c->pkgorder.n; i++) fprintf(f, " %s", c->pkgorder.v[i]);
		fprintf(f, "\n");
	}
	(void)from_pac;
}

// rewrite the whole config like a little gremlin. comments? gone. sorry.
int dump_config_thing(const char *path, config *c, int from_pac) {
	char tmp[4096];
	snprintf(tmp, sizeof tmp, "%s.nya-tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return -1;
	fprintf(f, "#\n# nya.conf\n");
	fprintf(f, "# pacman-compatible package manager configuration\n");
	if (from_pac) fprintf(f, "# generated from /etc/pacman.conf; rerun 'nya --read-paconfig' to resync\n");
	fprintf(f, "#\n");
	write_config_options(f, c, from_pac);
	int i, j;
	for (i = 0; i < c->nrepos; i++) {
		repo *r = c->repos[i];
		fprintf(f, "\n[%s]\n", r->name);
		for (j = 0; j < r->servers.n; j++) {
			fprintf(f, "Server = %s\n", r->servers.v[j]);
		}
	}
	fclose(f);
	rename(tmp, path);
	return 0;
}

// import pacman.conf. yes, we are stealing its homework.
int steal_pacman_config(config *c, const char *pacpath) {
	if (!is_a_file(pacpath)) return -1;
	parse_config_thing(c, pacpath, 0, NULL);
	return 0;
}

int save_config_thing(const char *path, const char *key, const char *val) {
	config *c = new_config_thing();
	if (is_a_file(path)) {
		if (parse_config_thing(c, path, 0, NULL) != 0) {
			free_config_thing(c);
			return -1;
		}
	} else {
		config *pac = new_config_thing();
		if (steal_pacman_config(pac, "/etc/pacman.conf") == 0) {
			free(c->rootdir); c->rootdir = dupe_string(pac->rootdir);
			free(c->dbpath); c->dbpath = dupe_string(pac->dbpath);
			free(c->arch); c->arch = dupe_string(pac->arch);
			meow_list_free(&c->cachedirs); c->cachedirs = pac->cachedirs;
			memset(&pac->cachedirs, 0, sizeof pac->cachedirs);
			meow_list_free(&c->siglevel); c->siglevel = pac->siglevel;
			memset(&pac->siglevel, 0, sizeof pac->siglevel);
			c->parallel = pac->parallel;
			c->color = pac->color;
			c->verbosepkglists = pac->verbosepkglists;
			int i;
			for (i = 0; i < c->nrepos; i++) repo_free(c->repos[i]);
			free(c->repos);
			c->repos = pac->repos; c->nrepos = pac->nrepos;
			pac->repos = NULL; pac->nrepos = 0;
		}
		free_config_thing(pac);
	}
	apply_config_key(c, NULL, key, val);
	figure_out_arch(c);
	int rc = dump_config_thing(path, c, 0);
	free_config_thing(c);
	return rc;
}

const char *default_config_path(void) {
	const char *env = getenv("NYA_CONF");
	if (env && *env) return env;
	return "/nya/nya.conf";
}
