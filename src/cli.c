// cli.c — turns "nya install foo" into a transaction, and also contains
// the entire flag soup. if you want a new command, start here and follow the switch. :3

#include "nya.h"

typedef struct {
	int op;
	int y, u, s, i, l, k, o, q, w, n, d, e, m, t, g, v;
	int aurup;
	int cclean;
	int cascade;
	int asdeps;
	int noconfirm;
	int overwrite;
	int prune;
	int apk;
	const char *config_path;
	const char *root_ov;
	const char *dbpath_ov;
	const char *cachedir_ov;
	const char *word;
	const char *output;
	const char *save_key;
	const char *save_val;
	meow_list targets;
	meow_list ignore;
	meow_list ignoregrp;
} meow_cli;

static void show_help(void) {
	printf("nya %s - pacman-compatible feature packed lightweight package manager\n", NYA_VERSION);
	printf("\nusage: nya [options] <operation> [targets...]\n");
	printf("\noperations:\n");
	printf("  nya install <pkg>...          install packages (same as -S)\n");
	printf("  nya remove <pkg>...           remove packages (same as -R)\n");
	printf("  nya search <term>...          search repos + AUR/nix/flatpak when enabled (same as -Ss)\n");
	printf("  nya fetch <pkg>...            download package files to ./ (or -o/--output <dir>)\n");
	printf("  nya sync                      synchronize package databases (same as -Sy)\n");
	printf("  nya update                    full system upgrade (sync + pacman + AUR + hosts + flatpak)\n");
	printf("  nya upgrade                   full system upgrade (same as update)\n");
	printf("  nya info <pkg>...             show package info (same as -Si)\n");
	printf("  nya list                      list installed packages (same as -Q)\n");
	printf("  nya files <pkg>...            list files of installed packages (same as -Ql)\n");
	printf("  nya check [<pkg>...]          verify installed files (same as -Qk, -kk deep)\n");
	printf("  nya owns <path>               find which package owns a file (same as -Qo)\n");
	printf("  nya clean [--all]             clean package cache (same as -Sc / -Scc)\n");
	printf("  nya aur search|info|install <name>...   Arch User Repository (set 'aur = true')\n");
	printf("  nya nix search|info|update|install <term>...    nixpkgs via nix (set 'nix = true')\n");
	printf("  nya -fp search|install|remove|list|update <app>...   flatpak integration\n");
	printf("  nya host install|remove|update <name>...   build & install/update from nya-hosts git repos\n");
	printf("  nya --readpkg                 scan installed packages and save to /nya/world\n");
	printf("  nya --remove-unneeded         remove packages not in /nya/world (with prompt)\n");
	printf("  nya apk add|del|update|upgrade|search|info|list|fetch|fix|audit|policy ...   apk-style verbs\n");
	printf("  nya add|del|fetch|fix|audit|policy ...   apk-ish aliases without the apk prefix\n");
	printf("\ninstall fallback order (set via PkgOrder, default: repos hosts aur nix flatpak):\n");
	printf("  nya --save pkgorder \"repos hosts aur nix flatpak\"\n");
	printf("\nsearch sources in 'nya search': searchaur = true, searchnix = true, searchflatpak = true, searchhost = true\n");
	printf("hosts repo: set 'hostsrepo = <url-or-dir>' in [options] (default: https://adachippp.github.io/nya-hosts)\n");
	printf("root elevation: set 'sudobin = sudo' or 'sudobin = doas' in [options] (default: sudo)\n");
	printf("  nya --save <key> <value>      save a config option (sudobin, aur, searchaur, etc.)\n");
	printf("  nya --read-paconfig [file]    import repositories from pacman.conf\n");
#ifdef NYA_DECLARATIVE
	printf("  nya apply                     declarative apply (/nya/config.lua -> install/remove)\n");
	printf("  nya rebuild                   rebuild system from declarative config\n");
	printf("  nya --makeconf / --makeconfig  seed /nya config from current system (NOT RECOMMENDED)\n");
	printf("  nya --migrate-configs         copy known /etc + xdg configs into /nya/decconfig/migrated\n");
#else
	printf("  (this build is imperative-only; rebuild with VARIANT=dec for declarative stuff)\n");
#endif
	printf("\npacman-compatible flags:\n");
	printf("  -S -Ss -Si -Sy -Su -Syu -Sw -Sc -Scc\n");
	printf("  -Q -Qs -Qi -Ql -Qk -Qo -Qm -Qd -Qe -Qt -Qu\n");
	printf("  -R -Rs -Rn -Rc -Ru   -U <file.pkg.tar.zst>...\n");
	printf("\noptions:\n");
	printf("  --noconfirm    --needed    --asdeps    --overwrite    --clean    --prune\n");
	printf("  --config <path> --root <dir> --dbpath <path> --cachedir <dir>\n");
	printf("  -o <dir> / --output <dir>     download destination for fetch\n");
	printf("  --color --nocolor --verbose --quiet --help --version\n");
	printf("  --user                  user-local install mode (~/.local/bin, ONLY for applications NOT things that should be ran as root)\n");
	printf("\nconfig options (set via nya --save <key> <value>):\n");
	printf("  sudobin = sudo|doas   aur = true|false   searchaur = true|false\n");
	printf("  searchhost = true|false   hostsrepo = <url>   aurfirst = true|false\n");
	printf("  RefreshAge = <seconds>  (default 21600 = 6h, DBs younger than this are skipped)\n");
	printf("  PkgOrder = repos hosts aur nix flatpak  (install fallback order)\n");
}

static int parse_long_thing(meow_cli *cl, const char *arg, int *i, int argc, char **argv) {
	if (strcmp(arg, "--save") == 0) {
		if (*i + 2 >= argc) return -1;
		cl->save_key = argv[++(*i)];
		cl->save_val = argv[++(*i)];
		cl->op = '!';
		return 0;
	}
	if (strcmp(arg, "--read-paconfig") == 0) {
		cl->op = 'P';
		return 0;
	}
	if (strcmp(arg, "--readpkg") == 0) {
		cl->op = 'W';
		return 0;
	}
	if (strcmp(arg, "--remove-unneeded") == 0) {
		cl->op = 'X';
		return 0;
	}
	if (strcmp(arg, "--user") == 0) {
		g_tiny_user_mode = 1;
		return 0;
	}
	if (strcmp(arg, "--noconfirm") == 0) {
		cl->noconfirm = 1;
		return 0;
	}
	if (strcmp(arg, "--no-cache") == 0 || strcmp(arg, "--no-progress") == 0) {
		return 0;
	}
	if (strcmp(arg, "--needed") == 0) return 0;
	if (strcmp(arg, "--asdeps") == 0) {
		cl->asdeps = 1;
		return 0;
	}
	if (strcmp(arg, "--asexplicit") == 0) {
		cl->asdeps = 0;
		return 0;
	}
	if (strcmp(arg, "--overwrite") == 0) {
		cl->overwrite = 1;
		return 0;
	}
	if (strcmp(arg, "--color") == 0) {
		g_pretty_colors = 1;
		return 0;
	}
	if (strcmp(arg, "--nocolor") == 0) {
		g_pretty_colors = 0;
		return 0;
	}
	if (strcmp(arg, "--verbose") == 0) {
		g_yapping = 1;
		return 0;
	}
	if (strcmp(arg, "--quiet") == 0) {
		cl->q = 1;
		return 0;
	}
	if (strcmp(arg, "--help") == 0) {
		cl->op = 'h';
		return 0;
	}
	if (strcmp(arg, "--version") == 0) {
		cl->op = 'V';
		return 0;
	}
	if (strcmp(arg, "--refresh") == 0) {
		cl->y = 1;
		return 0;
	}
	if (strcmp(arg, "--declarative") == 0 || strcmp(arg, "--apply") == 0) {
		cl->op = 'D';
		return 0;
	}
	if (strcmp(arg, "--makeconf") == 0 || strcmp(arg, "--makeconfig") == 0) {
		cl->op = 'M';
		return 0;
	}
	if (strcmp(arg, "--migrate-configs") == 0) {
		cl->op = 'G';
		return 0;
	}
	if (strcmp(arg, "--prune") == 0) {
		cl->prune = 1;
		return 0;
	}
	if (strcmp(arg, "--rebuild") == 0) {
		cl->op = 'B';
		return 0;
	}
	if (strcmp(arg, "--sysupgrade") == 0) {
		cl->u = 1;
		return 0;
	}
	if (strcmp(arg, "--search") == 0) {
		cl->s = 1;
		return 0;
	}
	if (strcmp(arg, "--info") == 0) {
		cl->i++;
		return 0;
	}
	if (strcmp(arg, "--files") == 0) {
		cl->l = 1;
		return 0;
	}
	if (strcmp(arg, "--check") == 0) {
		cl->k++;
		return 0;
	}
	if (strcmp(arg, "--owns") == 0) {
		cl->o = 1;
		return 0;
	}
	if (strcmp(arg, "--clean") == 0) {
		cl->cclean++;
		return 0;
	}
	if (strcmp(arg, "--all") == 0) {
		cl->cclean = 2;
		return 0;
	}
	if (strcmp(arg, "--download") == 0) {
		cl->w = 1;
		return 0;
	}
	if (strcmp(arg, "--nosave") == 0) {
		cl->n = 1;
		return 0;
	}
	if (strcmp(arg, "--recursive") == 0) {
		cl->s = 1;
		return 0;
	}
	if (strcmp(arg, "--cascade") == 0) {
		cl->cascade = 1;
		return 0;
	}
	if (strcmp(arg, "--unneeded") == 0) {
		cl->u = 1;
		return 0;
	}
	if (strcmp(arg, "--foreign") == 0) {
		cl->m = 1;
		return 0;
	}
	if (strcmp(arg, "--deps") == 0) {
		cl->d = 1;
		return 0;
	}
	if (strcmp(arg, "--explicit") == 0) {
		cl->e = 1;
		return 0;
	}
	if (strcmp(arg, "--orphans") == 0) {
		cl->t = 1;
		return 0;
	}
	if (strcmp(arg, "--upgrades") == 0) {
		cl->u = 1;
		return 0;
	}
	if (strcmp(arg, "--output") == 0) {
		if (*i + 1 >= argc) return -1;
		cl->output = argv[++(*i)];
		return 0;
	}
	if (strncmp(arg, "--output=", 9) == 0) {
		cl->output = arg + 9;
		return 0;
	}
	if (strncmp(arg, "--config=", 9) == 0) {
		cl->config_path = arg + 9;
		return 0;
	}
	if (strcmp(arg, "--config") == 0) {
		if (*i + 1 >= argc) return -1;
		cl->config_path = argv[++(*i)];
		return 0;
	}
	if (strncmp(arg, "--root=", 7) == 0) {
		cl->root_ov = arg + 7;
		return 0;
	}
	if (strcmp(arg, "--root") == 0) {
		if (*i + 1 >= argc) return -1;
		cl->root_ov = argv[++(*i)];
		return 0;
	}
	if (strncmp(arg, "--dbpath=", 9) == 0) {
		cl->dbpath_ov = arg + 9;
		return 0;
	}
	if (strcmp(arg, "--dbpath") == 0) {
		if (*i + 1 >= argc) return -1;
		cl->dbpath_ov = argv[++(*i)];
		return 0;
	}
	if (strncmp(arg, "--cachedir=", 11) == 0) {
		cl->cachedir_ov = arg + 11;
		return 0;
	}
	if (strcmp(arg, "--cachedir") == 0) {
		if (*i + 1 >= argc) return -1;
		cl->cachedir_ov = argv[++(*i)];
		return 0;
	}
	if (strncmp(arg, "--ignore=", 9) == 0) {
		meow_list tmp;
		memset(&tmp, 0, sizeof tmp);
		meow_list_split_ws(arg + 9, &tmp);
		int j;
		for (j = 0; j < tmp.n; j++) meow_list_add(&cl->ignore, tmp.v[j]);
		meow_list_free(&tmp);
		return 0;
	}
	if (strncmp(arg, "--ignoregroup=", 14) == 0) {
		meow_list tmp;
		memset(&tmp, 0, sizeof tmp);
		meow_list_split_ws(arg + 14, &tmp);
		int j;
		for (j = 0; j < tmp.n; j++) meow_list_add(&cl->ignoregrp, tmp.v[j]);
		meow_list_free(&tmp);
		return 0;
	}
	return -1;
}

static int parse_short_thing(meow_cli *cl, const char *arg, int *i, int argc, char **argv) {
	const char *p = arg + 1;
	while (*p) {
		switch (*p) {
		case 'S': cl->op = 'S'; break;
		case 'Q': cl->op = 'Q'; break;
		case 'R': cl->op = 'R'; break;
		case 'U': cl->op = 'U'; break;
		case 'y': cl->y = 1; break;
		case 'u': cl->u = 1; break;
		case 's': cl->s = 1; break;
		case 'i': cl->i++; break;
		case 'l': cl->l = 1; break;
		case 'k': cl->k++; break;
		case 'o':
			if (cl->op == 'S' && cl->w) {
				const char *val;
				if (p[1]) {
					val = p + 1;
					p += strlen(p) - 1;
				} else {
					if (*i + 1 >= argc) return -1;
					val = argv[++(*i)];
					p += strlen(p) - 1;
				}
				cl->output = val;
			} else cl->o = 1;
			break;
		case 'q': cl->q = 1; break;
		case 'w': cl->w = 1; break;
		case 'n': cl->n = 1; break;
		case 'd': cl->d = 1; break;
		case 'e': cl->e = 1; break;
		case 'm': cl->m = 1; break;
		case 't': cl->t = 1; break;
		case 'c': cl->cclean++; break;
		case 'g': cl->g = 1; break;
		case 'v': g_yapping = 1; break;
		case 'h': cl->op = 'h'; break;
		case 'V': cl->op = 'V'; break;
		case 'r':
		case 'b': {
			const char *val;
			if (p[1]) {
				val = p + 1;
				p += strlen(p) - 1;
			} else {
				if (*i + 1 >= argc) return -1;
				val = argv[++(*i)];
				p += strlen(p) - 1;
			}
			if (arg[1] == 'r') cl->root_ov = val;
			else cl->dbpath_ov = val;
			break;
		}
		default:
			error("invalid option -- '%c'", *p);
			return -1;
		}
		p++;
	}
	return 0;
}

static int english_command(meow_cli *cl, const char *w) {
	// a pigeon is watching me through the window.
	if (strcmp(w, "add") == 0) {
		cl->op = 'S';
		return 0;
	}
	if (strcmp(w, "del") == 0 || strcmp(w, "delete") == 0) {
		cl->op = 'R';
		return 0;
	}
	if (strcmp(w, "fetch") == 0) {
		cl->op = 'S';
		cl->w = 1;
		if (!cl->output) cl->output = ".";
		return 0;
	}
	if (strcmp(w, "fix") == 0) {
		cl->op = 'Q';
		cl->k = 1;
		return 0;
	}
	if (strcmp(w, "audit") == 0) {
		cl->op = 'Q';
		cl->k = 2;
		return 0;
	}
	if (strcmp(w, "policy") == 0) {
		cl->op = 'S';
		cl->i = 1;
		return 0;
	}
	if (strcmp(w, "install") == 0) {
		cl->op = 'S';
		return 0;
	}
	if (strcmp(w, "search") == 0) {
		cl->op = 'S';
		cl->s = 1;
		return 0;
	}
	if (strcmp(w, "remove") == 0 || strcmp(w, "uninstall") == 0) {
		cl->op = 'R';
		return 0;
	}
	if (strcmp(w, "sync") == 0) {
		cl->op = 'S';
		cl->y = 1;
		return 0;
	}
	if (strcmp(w, "update") == 0) {
		cl->op = 'S';
		cl->y = 1;
		if (!cl->apk) {
			cl->u = 1;
			cl->aurup = 1;
		}
		return 0;
	}
	if (strcmp(w, "upgrade") == 0) {
		cl->op = 'S';
		cl->y = 1;
		cl->u = 1;
		cl->aurup = 1;
		return 0;
	}
	if (strcmp(w, "info") == 0) {
		cl->op = 'S';
		cl->i = 1;
		return 0;
	}
	if (strcmp(w, "list") == 0) {
		cl->op = 'Q';
		return 0;
	}
	if (strcmp(w, "files") == 0) {
		cl->op = 'Q';
		cl->l = 1;
		return 0;
	}
	if (strcmp(w, "check") == 0) {
		cl->op = 'Q';
		cl->k = 1;
		return 0;
	}
	if (strcmp(w, "owns") == 0) {
		cl->op = 'Q';
		cl->o = 1;
		return 0;
	}
	if (strcmp(w, "clean") == 0) {
		cl->op = 'S';
		cl->cclean = 1;
		return 0;
	}
	if (strcmp(w, "nix") == 0) {
		cl->op = 'n';
		return 0;
	}
	if (strcmp(w, "aur") == 0) {
		cl->op = 'a';
		return 0;
	}
	if (strcmp(w, "flatpak") == 0) {
		cl->op = 'f';
		return 0;
	}
	if (strcmp(w, "host") == 0) {
		cl->op = 'H';
		return 0;
	}
	if (strcmp(w, "apply") == 0 || strcmp(w, "declarative") == 0 ||
	    strcmp(w, "decl") == 0 || strcmp(w, "converge") == 0 ||
	    strcmp(w, "reconcile") == 0) {
		cl->op = 'D';
		return 0;
	}
	if (strcmp(w, "makeconf") == 0 || strcmp(w, "makeconfig") == 0) {
		cl->op = 'M';
		return 0;
	}
	if (strcmp(w, "migrate-configs") == 0 || strcmp(w, "migrate-config") == 0) {
		cl->op = 'G';
		return 0;
	}
	if (strcmp(w, "rebuild") == 0) {
		cl->op = 'B';
		return 0;
	}
	if (strcmp(w, "config") == 0) {
		cl->op = 'c';
		return 0;
	}
	if (strcmp(w, "readpkg") == 0) {
		cl->op = 'W';
		return 0;
	}
	if (strcmp(w, "remove-unneeded") == 0) {
		cl->op = 'X';
		return 0;
	}
	return -1;
}

static void reload_the_databases(config *c) {
	free(g_repo_pkgs);
	g_repo_pkgs = NULL;
	g_n_repo_pkgs = 0;
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	g_n_installed = 0;
	load_everything(c);
}

// the pipeline: prepare, download, scan, conflict check, summary, ask, commit.
int send_it(config *c, meow_txn *t, int mode) {
	if (prepare_txn_thing(c, t) != 0) {
		free_txn_thing(t);
		return 1;
	}
	if (download_txn_things(c, t) != 0) {
		free_txn_thing(t);
		return 1;
	}
	if (scan_txn_archives(c, t) != 0) {
		free_txn_thing(t);
		return 1;
	}
	if (check_file_conflicts(c, t) != 0) {
		free_txn_thing(t);
		return 1;
	}
	print_txn_summary(c, t, mode);
	if (mode == 1) {
		if (!ask_yes_no("Do you want to remove these packages? ")) {
			msg("operation cancelled >.<");
			free_txn_thing(t);
			return 1;
		}
	} else if (mode == 0) {
		if (!ask_yes_no("Proceed with installation? ")) {
			msg("operation cancelled >.<");
			free_txn_thing(t);
			return 1;
		}
	}
	if (commit_the_chaos(c, t) != 0) {
		free_txn_thing(t);
		return 1;
	}

	if (g_tiny_user_mode) {
		int i;
		char localbin[4096];
		snprintf(localbin, sizeof localbin, "%s/.local/bin", g_user_home);
		make_dirs_go_brrr(localbin, 0755);
		for (i = 0; i < t->nadd; i++) {
			pkg *p = t->add[i];
			int j;
			for (j = 0; j < p->files.n; j++) {
				const char *f = p->files.v[j];
				if (strncmp(f, "usr/bin/", 8) == 0) {
					const char *basename = f + 8;
					char linkpath[4096];
					snprintf(linkpath, sizeof linkpath, "%s/%s", localbin, basename);
					char target[4096];
					snprintf(target, sizeof target, "%s/%s", c->rootdir, f);						unlink(linkpath);
					symlink(target, linkpath);
				}
			}
		}
	}
	if (has_systemd_junk(t)) {
		reload_daemons();
	}
	free_txn_thing(t);
	return 0;
}

static int steal_pacman_config_file(const char *dest, const char *pacpath) {
	if (is_a_file(dest)) {
		char bak[4096];
		snprintf(bak, sizeof bak, "%s.bak", dest);
		char *cp_argv[] = { (char *)"cp", (char *)"-a", (char *)dest, bak, NULL };
		run_thing(cp_argv);
		info("backed up %s to %s", dest, bak);
	}
	config *existing = NULL;
	if (is_a_file(dest)) existing = load_config_thing(dest, NULL);
	if (!existing) existing = new_config_thing();
	config *pac = new_config_thing();
	if (steal_pacman_config(pac, pacpath) != 0) {
		error("could not read pacman config %s", pacpath);
		free_config_thing(pac);
		free_config_thing(existing);
		return 1;
	}
	free(existing->rootdir);
	existing->rootdir = dupe_string(pac->rootdir);
	free(existing->dbpath);
	existing->dbpath = dupe_string(pac->dbpath);
	free(existing->arch);
	existing->arch = dupe_string(pac->arch);
	meow_list_free(&existing->cachedirs);
	existing->cachedirs = pac->cachedirs;
	memset(&pac->cachedirs, 0, sizeof pac->cachedirs);
	meow_list_free(&existing->siglevel);
	existing->siglevel = pac->siglevel;
	memset(&pac->siglevel, 0, sizeof pac->siglevel);
	meow_list_free(&existing->holdpkg);
	existing->holdpkg = pac->holdpkg;
	memset(&pac->holdpkg, 0, sizeof pac->holdpkg);
	meow_list_free(&existing->ignorepkg);
	existing->ignorepkg = pac->ignorepkg;
	memset(&pac->ignorepkg, 0, sizeof pac->ignorepkg);
	meow_list_free(&existing->ignoregrp);
	existing->ignoregrp = pac->ignoregrp;
	memset(&pac->ignoregrp, 0, sizeof pac->ignoregrp);
	meow_list_free(&existing->noupgrade);
	existing->noupgrade = pac->noupgrade;
	memset(&pac->noupgrade, 0, sizeof pac->noupgrade);
	existing->parallel = pac->parallel;
	existing->color = pac->color;
	existing->verbosepkglists = pac->verbosepkglists;
	int i;
	for (i = 0; i < existing->nrepos; i++) repo_free(existing->repos[i]);
	free(existing->repos);
	existing->repos = pac->repos;
	existing->nrepos = pac->nrepos;
	pac->repos = NULL;
	pac->nrepos = 0;
	free_config_thing(pac);
	if (dump_config_thing(dest, existing, 1) != 0) {
		error("could not write config to %s", dest);
		free_config_thing(existing);
		return 1;
	}
	msg("read pacman config from %s into %s", pacpath, dest);
	free_config_thing(existing);
	return 0;
}

static void show_config(config *c) {
	int i, j;
	printf("RootDir       = %s\n", c->rootdir);
	printf("DBPath        = %s\n", c->dbpath);
	for (i = 0; i < c->cachedirs.n; i++) printf("CacheDir      = %s\n", c->cachedirs.v[i]);
	printf("Architecture  = %s\n", c->arch);
	printf("ParallelDl    = %d\n", c->parallel);
	printf("aur           = %s\n", c->aur ? "true" : "false");
	printf("nix           = %s\n", c->nix ? "true" : "false");
	printf("SearchHost    = %s\n", (c->searchhost >= 0 ? c->searchhost : 1) ? "true" : "false");
	printf("HostsRepo     = %s\n", c->hostsrepo ? c->hostsrepo : "(none)");
	printf("AurFirst      = %s\n", c->aurfirst ? "true" : "false");
	if (c->pkgorder.n > 0) {
		printf("PkgOrder      = ");
		for (i = 0; i < c->pkgorder.n; i++) printf("%s%s", c->pkgorder.v[i], i < c->pkgorder.n - 1 ? " " : "");
		printf("\n");
	}
	for (i = 0; i < c->nrepos; i++) {
		repo *r = c->repos[i];
		printf("\n[%s]\n", r->name);
		for (j = 0; j < r->servers.n; j++) printf("Server = %s\n", r->servers.v[j]);
	}
	return;
}

// the big switchboard. parse flags, load config, maybe sudo, load dbs, dispatch. meow.
int nya_main(int argc, char **argv) {
	if (argc >= 2 && strcmp(argv[1], "-fp") == 0) {
		return run_flatpak(argc - 2, argv + 2);
	}
	const char *prog = strrchr(argv[0], '/');
	prog = prog ? prog + 1 : argv[0];
	int apk_mode = strcmp(prog, "apk") == 0;
	meow_cli cl;
	memset(&cl, 0, sizeof cl);
	cl.apk = apk_mode;
	int i;
	for (i = 1; i < argc; i++) {
		const char *arg = argv[i];
		if (strcmp(arg, "--") == 0) {
			for (i++; i < argc; i++) meow_list_add(&cl.targets, argv[i]);
			break;
		}
		if (arg[0] == '-' && arg[1] == '-') {
			if (parse_long_thing(&cl, arg, &i, argc, argv) != 0) {
				error("invalid option '%s' (use -h for help)", arg);
				meow_list_free(&cl.targets);
				return 1;
			}
			continue;
		}
		if (arg[0] == '-' && arg[1] != '\0') {
			if (parse_short_thing(&cl, arg, &i, argc, argv) != 0) {
				meow_list_free(&cl.targets);
				return 1;
			}
			continue;
		}
		if (cl.op == 0 && cl.targets.n == 0) {
			if (!cl.apk && strcmp(arg, "apk") == 0) {
				cl.apk = 1;
				continue;
			}
			if (english_command(&cl, arg) == 0) {
				if (cl.op == 'n' || cl.op == 'a' || cl.op == 'f' || cl.op == 'H' || cl.op == 'D') {
					if (i + 1 < argc && argv[i + 1][0] != '-' &&
					    (cl.op != 'D' || strcmp(argv[i + 1], "apply") == 0)) {
						cl.word = argv[++i];
					}
				}
				continue;
			}
		}
		meow_list_add(&cl.targets, arg);
	}
	if (cl.op == 'h') {
		show_help();
		meow_list_free(&cl.targets);
		return 0;
	}
	if (cl.op == 'V') {
		printf("nya %s (pacman-compatible package manager)\n", NYA_VERSION);
		meow_list_free(&cl.targets);
		return 0;
	}
	if (cl.op == 0) {
		error("no operation specified (use -h for help)");
		meow_list_free(&cl.targets);
		return 1;
	}
	if (cl.op == 'P') {
		const char *pacpath = cl.targets.n > 0 ? cl.targets.v[0] : "/etc/pacman.conf";
		char dest[4096];
		int dest_is_default = 0;
		if (cl.config_path) snprintf(dest, sizeof dest, "%s", cl.config_path);
		else if (getenv("NYA_CONF") && *getenv("NYA_CONF")) snprintf(dest, sizeof dest, "%s", getenv("NYA_CONF"));
		else { snprintf(dest, sizeof dest, "/etc/nya.conf"); dest_is_default = 1; }
		if (geteuid() != 0 && dest_is_default) {
			const char *sudobin = "sudo";
			char sudobin_buf[64] = "sudo";
			config *tmpc = find_config_thing();
			if (tmpc && tmpc->sudobin && *tmpc->sudobin) {
				snprintf(sudobin_buf, sizeof sudobin_buf, "%s", tmpc->sudobin);
				sudobin = sudobin_buf;
			}
			if (tmpc) free_config_thing(tmpc);
			char **args = gimme_zeroed_mem(argc + 2, sizeof *args);
			args[0] = (char *)sudobin;
			int ai;
			for (ai = 0; ai < argc; ai++) args[ai + 1] = argv[ai];
			args[argc + 1] = NULL;
			execvp(sudobin, args);
			error("failed to elevate via '%s' (install it, or run nya as root)", sudobin);
			free(args);
			meow_list_free(&cl.targets);
			return 1;
		}
		int rc = steal_pacman_config_file(dest, pacpath);
		meow_list_free(&cl.targets);
		return rc;
	}
	if (cl.save_key && cl.save_val) {
		const char *path = cl.config_path ? cl.config_path : default_config_path();
		char dir[4096];
		snprintf(dir, sizeof dir, "%s", path);
		char *slash = strrchr(dir, '/');
		if (slash) {
			*slash = '\0';
			make_dirs_go_brrr(dir, 0755);
		}
		if (save_config_thing(path, cl.save_key, cl.save_val) != 0) {
			error("failed to save %s = %s to %s", cl.save_key, cl.save_val, path);
			meow_list_free(&cl.targets);
			return 1;
		}
		if (strcmp(cl.save_key, "pkgorder") == 0) {
			meow_list saved;
			memset(&saved, 0, sizeof saved);
			meow_list_split_ws(cl.save_val, &saved);
			if (saved.n == 0) {
				error("pkgorder must contain at least one source");
				meow_list_free(&saved);
				meow_list_free(&cl.targets);
				return 1;
			}
			int j;
			for (j = 0; j < saved.n; j++) {
				if (strcmp(saved.v[j], "repos") != 0 &&
					strcmp(saved.v[j], "hosts") != 0 &&
					strcmp(saved.v[j], "aur") != 0 &&
					strcmp(saved.v[j], "nix") != 0 &&
					strcmp(saved.v[j], "flatpak") != 0) {
					error("invalid pkgorder source '%s' (must be repos, hosts, aur, nix, or flatpak)", saved.v[j]);
					meow_list_free(&saved);
					meow_list_free(&cl.targets);
					return 1;
				}
			}
			meow_list_free(&saved);
		}
		msg("saved %s = %s in %s", cl.save_key, cl.save_val, path);
		meow_list_free(&cl.targets);
		return 0;
	}
	config *c;
	int generated = 0;
	if (cl.config_path) c = load_config_thing(cl.config_path, &generated);
	else c = find_config_thing();
	if (!c) {
		meow_list_free(&cl.targets);
		return 1;
	}
	(void)generated;
	if (cl.root_ov) {
		free(c->rootdir);
		c->rootdir = dupe_string(cl.root_ov);
	}
	if (cl.dbpath_ov) {
		free(c->dbpath);
		c->dbpath = dupe_string(cl.dbpath_ov);
	}
	if (cl.cachedir_ov && !meow_list_has(&c->cachedirs, cl.cachedir_ov)) meow_list_add(&c->cachedirs, cl.cachedir_ov);
	if (cl.ignore.n) {
		int j;
		for (j = 0; j < cl.ignore.n; j++) {
			if (!meow_list_has(&c->ignorepkg, cl.ignore.v[j])) meow_list_add(&c->ignorepkg, cl.ignore.v[j]);
		}
	}
	if (cl.ignoregrp.n) {
		int j;
		for (j = 0; j < cl.ignoregrp.n; j++) {
			if (!meow_list_has(&c->ignoregrp, cl.ignoregrp.v[j])) meow_list_add(&c->ignoregrp, cl.ignoregrp.v[j]);
		}
	}
	char *rooted;
	rooted = (char *)rooted_path(c, c->dbpath);
	if (rooted != c->dbpath) {
		free(c->dbpath);
		c->dbpath = dupe_string(rooted);
	}
	meow_list rooted_cachedirs;
	memset(&rooted_cachedirs, 0, sizeof rooted_cachedirs);
	int j;
	for (j = 0; j < c->cachedirs.n; j++) {
		rooted = (char *)rooted_path(c, c->cachedirs.v[j]);
		meow_list_add(&rooted_cachedirs, rooted);
	}
	meow_list_free(&c->cachedirs);
	c->cachedirs = rooted_cachedirs;
	rooted = (char *)rooted_path(c, c->nyacache);
	if (rooted != c->nyacache) {
		free(c->nyacache);
		c->nyacache = dupe_string(rooted);
	}
	if (c->logfile && *c->logfile) set_log_thing(c->logfile);
	g_no_questions = cl.noconfirm;
	g_yolo_mode = cl.overwrite;
	if (cl.cclean > 0 && cl.targets.n > 0) g_no_cache = 1;
	g_prune_orphans = cl.prune;
	if (cl.op == 'B') g_rebuild_unused = 1;

	if (g_tiny_user_mode) {
		warn("--user mode: installing to ~/.local (user apps only, NOT root/system tools!)");
		const char *home = getenv("HOME");
		if (!home || !*home) {
			error("--user requires $HOME to be set");
			free_config_thing(c);
			meow_list_free(&cl.targets);
			return 1;
		}
		g_user_home = dupe_string(home);
		char user_root[4096];
		snprintf(user_root, sizeof user_root, "%s/.local", home);
		free(c->rootdir);
		c->rootdir = dupe_string(user_root);
		char user_db[4096];
		snprintf(user_db, sizeof user_db, "%s/.local/share/nya", home);
		free(c->dbpath);
		c->dbpath = dupe_string(user_db);
		meow_list_free(&c->cachedirs);
		char user_cache[4096];
		snprintf(user_cache, sizeof user_cache, "%s/.cache/nya", home);
		meow_list_add(&c->cachedirs, user_cache);
		char user_nyacache[4096];
		snprintf(user_nyacache, sizeof user_nyacache, "%s/.cache/nya", home);
		free(c->nyacache);
		c->nyacache = dupe_string(user_nyacache);
		char user_log[4096];
		snprintf(user_log, sizeof user_log, "%s/.cache/nya/nya.log", home);
		free(c->logfile);
		c->logfile = dupe_string(user_log);
		set_log_thing(c->logfile);

		make_dirs_go_brrr(c->dbpath, 0755);
		make_dirs_go_brrr(c->nyacache, 0755);
		char user_bin[4096];
		snprintf(user_bin, sizeof user_bin, "%s/.local/bin", home);
		make_dirs_go_brrr(user_bin, 0755);

		if (access(c->nyacache, W_OK) != 0) {
			warn("cache %s is not writable (root-owned?), using /tmp fallback", c->nyacache);
			char fallback[4096];
			snprintf(fallback, sizeof fallback, "/tmp/nya-cache-%d", (int)getuid());
			yeet_path(fallback);
			make_dirs_go_brrr(fallback, 0755);
			free(c->nyacache);
			c->nyacache = dupe_string(fallback);
			meow_list_free(&c->cachedirs);
			meow_list_add(&c->cachedirs, c->nyacache);
		}
	}
	if (cl.op == 'c') {
		show_config(c);
		free_config_thing(c);
		meow_list_free(&cl.targets);
		return 0;
	}
	if (!g_tiny_user_mode && geteuid() != 0 && strcmp(c->rootdir, "/") == 0) {
		int need_root = 0;
		if (cl.op == 'R' || cl.op == 'U') need_root = 1;
		else if (cl.op == 'S') need_root = cl.y || cl.u || cl.cclean > 0 || (cl.targets.n > 0 && !cl.s && !cl.w && cl.i == 0);
		else if (cl.op == 'a' && cl.word && strcmp(cl.word, "install") == 0) need_root = 1;
		else if (cl.op == 'H' && cl.word && strcmp(cl.word, "install") == 0) need_root = 1;
#ifdef NYA_DECLARATIVE
		else if (cl.op == 'D' || cl.op == 'M' || cl.op == 'B' || cl.op == 'G') need_root = 1;
#endif
		else if (cl.op == 'W') need_root = 1;  
		else if (cl.op == 'X') need_root = 1;  
		if (need_root) {
			char **args = gimme_zeroed_mem(argc + 2, sizeof *args);
			args[0] = c->sudobin;
			int ai;
			for (ai = 0; ai < argc; ai++) args[ai + 1] = argv[ai];
			args[argc + 1] = NULL;
			execvp(c->sudobin, args);
			error("failed to elevate via '%s' (install it, or run nya as root)", c->sudobin);
			free(args);
			free_config_thing(c);
			meow_list_free(&cl.targets);
			return 1;
		}
	}
	int needs_dbs = 0;
	int load_mode = 0;  
	if (cl.op == 'Q') {
		needs_dbs = 1;
		if (cl.m || cl.u) load_mode = 4;      /* sync metadata + local metadata */
		else if (cl.o) load_mode = 2;         /* need the file owner map */
		else load_mode = 3;                   /* local metadata only */
	} else if (cl.op == 'R' || cl.op == 'W' || cl.op == 'X') {
		needs_dbs = 1;
		load_mode = 2;  /* local database + file owner map */
	} else if (cl.op == 'U') {
		needs_dbs = 1;
		load_mode = 0;
	} else if (cl.op == 'S') {
		if (cl.y && !cl.u && !cl.s && cl.i == 0 && cl.cclean == 0 && cl.targets.n == 0) {
			needs_dbs = 0;  
		} else if (cl.s || cl.i > 0) {
			/* search/info need full sync metadata, but not local file lists
			 * or the expensive file-owner map */
			needs_dbs = 1;
			load_mode = 4;
		} else if (cl.targets.n > 0 && cl.i == 0 && cl.s == 0) {
			
			needs_dbs = 1;
			load_mode = 5;  /* sync metadata + local file owner map */
		} else {
			needs_dbs = 1;
			load_mode = 4;  /* upgrade check needs metadata, not file lists */
		}
	} else if (cl.op == 'a' || cl.op == 'H' || cl.op == 'D' || cl.op == 'M' || cl.op == 'B') {
		needs_dbs = 1;
		load_mode = 0;  
	}
	if (needs_dbs) {
		if (load_mode == 1) {
			load_everything_light(c);
		} else if (load_mode == 2) {
			load_local_db(c);
		} else if (load_mode == 3) {
			load_local_db_light(c);
		} else if (load_mode == 4) {
			load_all_sync_dbs(c);
			load_local_db_light(c);
		} else if (load_mode == 5) {
			load_all_sync_dbs(c);
			load_local_db(c);
		} else {
			load_everything(c);
		}
		check_db_corruption(c);
	}
	int rc = 0;
	switch (cl.op) {
	case 'Q': {
		if (cl.o) {
			if (cl.targets.n == 0) {
				error("no path specified");
				rc = 1;
			} else rc = owns_stuff(c, cl.targets.v[0]);
		} else if (cl.i > 0) {
			if (cl.targets.n == 0) {
				error("no package specified");
				rc = 1;
			} else rc = info_stuff(c, (const char **)cl.targets.v, cl.targets.n, 1, cl.i > 1);
		} else if (cl.l) {
			if (cl.targets.n == 0) {
				meow_list all;
				memset(&all, 0, sizeof all);
				for (j = 0; j < g_n_installed; j++) meow_list_add(&all, g_installed_pkgs[j]->name);
				rc = files_stuff(c, (const char **)all.v, all.n);
				meow_list_free(&all);
			} else rc = files_stuff(c, (const char **)cl.targets.v, cl.targets.n);
		} else if (cl.k > 0) {
			if (cl.targets.n == 0) {
				meow_list all;
				memset(&all, 0, sizeof all);
				for (j = 0; j < g_n_installed; j++) meow_list_add(&all, g_installed_pkgs[j]->name);
				rc = check_stuff(c, (const char **)all.v, all.n, cl.k > 1);
				meow_list_free(&all);
			} else rc = check_stuff(c, (const char **)cl.targets.v, cl.targets.n, cl.k > 1);
		} else if (cl.s) {
			rc = 0;
			search_stuff(c, (const char **)cl.targets.v, cl.targets.n, 1);
		} else if (cl.u) {
			rc = list_stuff(c, 0, 0, 0, 0, 1);
		} else {
			rc = list_stuff(c, cl.m, cl.d, cl.e, cl.t, 0);
		}
		break;
	}
	case 'S': {
		if (cl.cclean > 0 && cl.targets.n == 0) {
			rc = clean_stuff(c, cl.cclean > 1);
			break;
		}
		if (cl.s) {
			if (cl.targets.n == 0) {
				error("no search terms specified");
				rc = 1;
				break;
			}
			rc = 0;
			search_stuff(c, (const char **)cl.targets.v, cl.targets.n, 0);
			if (c->searchhost >= 0 ? c->searchhost : 1) {
				search_hosts(c, (const char **)cl.targets.v, cl.targets.n);
			}
			if (c->searchaur >= 0 ? c->searchaur : c->aur) {
				search_aur_any(c, (const char **)cl.targets.v, cl.targets.n);
			}
			if (c->searchnix > 0) {
				search_nix_any(c, (const char **)cl.targets.v, cl.targets.n);
			}
			if (c->searchflatpak > 0) {
				search_flatpak(c, (const char **)cl.targets.v, cl.targets.n);
			}
			break;
		}
		if (cl.i > 0) {
			if (cl.targets.n == 0) {
				error("no package specified");
				rc = 1;
				break;
			}
			rc = info_stuff(c, (const char **)cl.targets.v, cl.targets.n, 0, cl.i > 1);
			break;
		}
		if (cl.y) {
			rc = refresh_the_databases(c, 1);
			if (rc != 0) break;
			reload_the_databases(c);
			if (!cl.u && cl.targets.n == 0) break;
		}
		if (cl.u) {
			if (cl.targets.n > 0) {
				error("cannot upgrade and install packages in the same operation");
				rc = 1;
				break;
			}
			meow_txn t;
			start_txn_thing(&t, c);
			if (plan_upgrade(c, &t) != 0) {
				free_txn_thing(&t);
				rc = 1;
				break;
			}
			if (cl.aurup && c->aur) {
				if (update_aur_stuff(c, &t) != 0) {
					free_txn_thing(&t);
					rc = 1;
					break;
				}
			}
			if (load_mode == 4 && t.nadd > 0) {
				/* The transaction needs the file owner map for conflict
				 * checks; load it only when there is work to do. */
				load_local_db(c);
			}
			if (t.nadd == 0 && t.nrm == 0) {
				msg("there is nothing to do mreow~");
				free_txn_thing(&t);
			} else {
				rc = send_it(c, &t, 2);
			}
			if (rc == 0) update_hosts(c, NULL, 0);
			if (rc == 0) update_flatpak(c);
#ifdef NYA_DECLARATIVE
			if (rc == 0 && c->declarative) {
				char dcfg[4096], old_dcfg[4096];
				if (c->rootdir && strcmp(c->rootdir, "/") == 0) {
					snprintf(dcfg, sizeof dcfg, "%s", "/nya/config.lua");
					snprintf(old_dcfg, sizeof old_dcfg, "%s", "/nya/config.nya");
				} else {
					snprintf(dcfg, sizeof dcfg, "%s/nya/config.lua", c->rootdir ? c->rootdir : "/");
					snprintf(old_dcfg, sizeof old_dcfg, "%s/nya/config.nya", c->rootdir ? c->rootdir : "/");
				}
				if (is_a_file(dcfg) || is_a_file(old_dcfg)) {
					msg("applying declarative configuration...");
					int drc = apply_declarative_stuff(c);
					if (drc != 0) rc = drc;
				}
			}
#endif
			break;
		}
		if (cl.targets.n == 0) {
			error("no targets specified (use -h for help)");
			rc = 1;
			break;
		}
		meow_txn t;
		start_txn_thing(&t, c);
		meow_list notfound;
		memset(&notfound, 0, sizeof notfound);
		if (plan_install(c, (const char **)cl.targets.v, cl.targets.n, &t, &notfound) != 0) {
			free_txn_thing(&t);
			meow_list_free(&notfound);
			rc = 1;
			break;
		}
		if (notfound.n > 0) {

			if (flatpak_is_here()) {
				char **fpargs = gimme_zeroed_mem(notfound.n + 2, sizeof *fpargs);
				fpargs[0] = "install";
				for (j = 0; j < notfound.n; j++) fpargs[j + 1] = notfound.v[j];
				if (run_flatpak(notfound.n + 1, fpargs) != 0) {
					for (j = 0; j < notfound.n; j++) error("target not found: %s", notfound.v[j]);
					free(fpargs);
					free_txn_thing(&t);
					meow_list_free(&notfound);
					rc = 1;
					break;
				}
				free(fpargs);
			} else {
				for (j = 0; j < notfound.n; j++) error("target not found: %s", notfound.v[j]);
				free_txn_thing(&t);
				meow_list_free(&notfound);
				rc = 1;
				break;
			}
		}
		meow_list_free(&notfound);
		if (t.nadd == 0 && t.nrm == 0) {

			free_txn_thing(&t);
			rc = 0;
			break;
		}
		if (cl.w) {
			if (prepare_txn_thing(c, &t) != 0) {
				free_txn_thing(&t);
				rc = 1;
				break;
			}
			int frc;
			if (cl.output) {
				/* fetch drops archives in the requested directory instead
				 * of the configured package cache. */
				meow_list saved_cache = c->cachedirs;
				memset(&c->cachedirs, 0, sizeof c->cachedirs);
				meow_list_add(&c->cachedirs, cl.output);
				frc = download_txn_things(c, &t);
				if (frc == 0) frc = copy_local_txn_packages(&t, cl.output);
				meow_list_free(&c->cachedirs);
				c->cachedirs = saved_cache;
			} else {
				frc = download_txn_things(c, &t);
			}
			if (frc != 0) {
				free_txn_thing(&t);
				rc = 1;
				break;
			}
			free_txn_thing(&t);
			break;
		}
		{
		rc = send_it(c, &t, 0);
		}
		break;
	}
	case 'R': {
		if (cl.targets.n == 0) {
			error("no targets specified (use -h for help)");
			rc = 1;
			break;
		}
		meow_txn t;
		start_txn_thing(&t, c);
		meow_list notfound;
		memset(&notfound, 0, sizeof notfound);
		if (plan_remove(c, (const char **)cl.targets.v, cl.targets.n, cl.s, cl.n, cl.cclean > 0, cl.u, &t, &notfound) != 0) {
			free_txn_thing(&t);
			meow_list_free(&notfound);
			rc = 1;
			break;
		}
		if (notfound.n > 0) {

			if (flatpak_is_here()) {
				char **fpargs = gimme_zeroed_mem(notfound.n + 2, sizeof *fpargs);
				fpargs[0] = "uninstall";
				for (j = 0; j < notfound.n; j++) fpargs[j + 1] = notfound.v[j];
				if (run_flatpak(notfound.n + 1, fpargs) != 0) {
					for (j = 0; j < notfound.n; j++) error("target not found: %s", notfound.v[j]);
					free(fpargs);
					free_txn_thing(&t);
					meow_list_free(&notfound);
					rc = 1;
					break;
				}
				free(fpargs);
			} else {
				for (j = 0; j < notfound.n; j++) error("target not found: %s", notfound.v[j]);
				free_txn_thing(&t);
				meow_list_free(&notfound);
				rc = 1;
				break;
			}
		}
		meow_list_free(&notfound);
		if (t.nadd == 0 && t.nrm == 0) {

			free_txn_thing(&t);
			rc = 0;
			break;
		}
		rc = send_it(c, &t, 1);
		break;
	}
	case 'U': {
		if (cl.targets.n == 0) {
			error("no package files specified (use -h for help)");
			rc = 1;
			break;
		}
		meow_txn t;
		start_txn_thing(&t, c);
		if (plan_install(c, (const char **)cl.targets.v, cl.targets.n, &t, NULL) != 0) {
			free_txn_thing(&t);
			rc = 1;
			break;
		}
		rc = send_it(c, &t, 0);
		break;
	}
	case 'D': {
#ifdef NYA_DECLARATIVE
		rc = apply_declarative_stuff(c);
#else
		error("this nya was built imperative-only (no declarative support)");
		rc = 1;
#endif
		break;
	}
	case 'M': {
#ifdef NYA_DECLARATIVE
		rc = make_conf_stuff(c);
#else
		error("this nya was built imperative-only (no --makeconfig support)");
		rc = 1;
#endif
		break;
	}
	case 'B': {
#ifdef NYA_DECLARATIVE
		rc = apply_declarative_stuff(c);
#else
		error("this nya was built imperative-only (no declarative rebuild)");
		rc = 1;
#endif
		break;
	}
	case 'G': {
#ifdef NYA_DECLARATIVE
		rc = migrate_configs_stuff(c);
#else
		error("this nya was built imperative-only (no config migration)");
		rc = 1;
#endif
		break;
	}
	case 'n': {
		if (!cl.word) {
			error("nix operation required: search|info|update|install");
			rc = 1;
			break;
		}
		
		if (!c->nix) {
			
		} else if (geteuid() != 0 && c->sudobin && *c->sudobin) {
			int nix_needs_root = (strcmp(cl.word, "search") == 0 ||
			                      strcmp(cl.word, "info") == 0 ||
			                      strcmp(cl.word, "update") == 0);
			if (nix_needs_root) {
				char **args = gimme_zeroed_mem(argc + 2, sizeof *args);
				args[0] = c->sudobin;
				int ai;
				for (ai = 0; ai < argc; ai++) args[ai + 1] = argv[ai];
				args[argc + 1] = NULL;
				execvp(c->sudobin, args);
				error("failed to elevate via '%s' (install it, or run nya as root)", c->sudobin);
				free(args);
				free_config_thing(c);
				meow_list_free(&cl.targets);
				return 1;
			}
		}
		if (strcmp(cl.word, "search") == 0) {
			if (cl.targets.n == 0) {
				error("no search term specified");
				rc = 1;
			} else rc = search_nix(c, cl.targets.v[0]);
		} else if (strcmp(cl.word, "info") == 0) {
			if (cl.targets.n == 0) {
				error("no package specified");
				rc = 1;
			} else rc = nix_info_thing(c, cl.targets.v[0]);
		} else if (strcmp(cl.word, "update") == 0) {
			rc = update_nix(c);
		} else if (strcmp(cl.word, "install") == 0) {
			if (cl.targets.n == 0) {
				error("no package specified");
				rc = 1;
			} else {
				int j;
				for (j = 0; j < cl.targets.n; j++) {
					if (install_nix(c, cl.targets.v[j]) != 0) rc = 1;
				}
			}
		} else {
			error("unknown nix operation '%s'", cl.word);
			rc = 1;
		}
		break;
	}
	case 'a': {
		if (!cl.word) {
			error("aur operation required: search|info|install");
			rc = 1;
			break;
		}
		if (strcmp(cl.word, "search") == 0) {
			if (cl.targets.n == 0) {
				error("no search term specified");
				rc = 1;
			} else {
			rc = search_aur_multi(c, (const char **)cl.targets.v, cl.targets.n);
		}
		} else if (strcmp(cl.word, "info") == 0) {
			if (cl.targets.n == 0) {
				error("no package specified");
				rc = 1;
			} else rc = aur_info_thing(c, cl.targets.v[0]);
		} else if (strcmp(cl.word, "install") == 0) {
			meow_txn t;
			start_txn_thing(&t, c);
			int ok = 1;
			for (j = 0; j < cl.targets.n; j++) {
				if (build_install_aur(c, cl.targets.v[j], &t) != 0) {
					ok = 0;
					break;
				}
			}
			if (ok && t.nadd > 0) rc = send_it(c, &t, 0);
			else {
				free_txn_thing(&t);
				rc = ok ? 0 : 1;
			}
		} else {
			error("unknown aur operation '%s'", cl.word);
			rc = 1;
		}
		break;
	}
	case 'H': {
		if (!cl.word) {
			error("host operation required: install|remove|update");
			rc = 1;
			break;
		}
		if (strcmp(cl.word, "install") == 0) {
			if (cl.targets.n == 0) {
				error("no host specified");
				rc = 1;
				break;
			}
			for (j = 0; j < cl.targets.n; j++) {
				if (install_host_thing(c, cl.targets.v[j]) != 0) rc = 1;
			}
		} else if (strcmp(cl.word, "update") == 0) {
			rc = update_hosts(c, (const char **)cl.targets.v, cl.targets.n);
		} else if (strcmp(cl.word, "remove") == 0) {
			if (cl.targets.n == 0) {
				error("no host specified");
				rc = 1;
				break;
			}
			meow_txn t;
			start_txn_thing(&t, c);
			meow_list notfound;
			memset(&notfound, 0, sizeof notfound);
			if (plan_remove(c, (const char **)cl.targets.v, cl.targets.n, 0, 0, 0, 0, &t, &notfound) != 0) {
				free_txn_thing(&t);
				meow_list_free(&notfound);
				rc = 1;
				break;
			}
			if (notfound.n > 0) {
				for (j = 0; j < notfound.n; j++) error("target not found: %s", notfound.v[j]);
				free_txn_thing(&t);
				meow_list_free(&notfound);
				rc = 1;
				break;
			}
			meow_list_free(&notfound);
			rc = send_it(c, &t, 1);
		} else {
			error("unknown host operation '%s'", cl.word);
			rc = 1;
		}
		break;
	}
	case 'f': {
		if (!cl.word) {
			error("flatpak operation required: search|install|remove|list|update");
			rc = 1;
			break;
		}
		char **args = gimme_zeroed_mem(cl.targets.n + 2, sizeof *args);
		args[0] = (char *)cl.word;
		for (j = 0; j < cl.targets.n; j++) args[j + 1] = cl.targets.v[j];
		rc = run_flatpak(cl.targets.n + 1, args);
		free(args);
		break;
	}
	case 'W': {
		rc = save_world_stuff(c);
		break;
	}
	case 'X': {
		rc = yeet_unneeded_stuff(c);
		break;
	}
	default:
		error("no operation specified (use -h for help)");
		rc = 1;
	}
	free_config_thing(c);
	meow_list_free(&cl.targets);

	if (rc == 0) printf("\n%s:3 mreow~ %soperation succeeded!\n", col_green(), col_reset());
	return rc;
}
