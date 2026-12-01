// aur.c — download recipe -> build with makepkg -> install the tarball.
// do not run makepkg as root, please. the diva will refuse. :3

#include "nya.h"
#include <pwd.h>
#include <ftw.h>

static char *url_encode(const char *s) {
	static const char hex[] = "0123456789ABCDEF";
	char *out = gimme_mem(strlen(s) * 3 + 1);
	char *p = out;
	while (*s) {
		unsigned char c = *s;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') *p++ = c;
		else {
			*p++ = '%';
			*p++ = hex[c >> 4];
			*p++ = hex[c & 15];
		}
		s++;
	}
	*p = '\0';
	return out;
}

static int aur_is_on(config *c) {
	if (!c->aur) {
		error("AUR support is disabled (set 'aur = true' in %s)", c->path);
		return 0;
	}
	return 1;
}

// arch's compromised AUR package list. the /download URL gives plain markdown,
// not the HTML page. if you use the normal page URL the parser eats HTML and cries :3
#define MALWARE_URL "https://md.archlinux.org/s/SxbqukK6IA/download"
#define MALWARE_INFO_URL "https://md.archlinux.org/s/SxbqukK6IA"

static meow_map *g_malware_list = NULL;
static int g_malware_state = 0;

static void malware_load_url(config *c, const char *url, meow_map *m) {
	char *data;
	long len;
	if (download_memory_quick(c, url, &data, &len, 15) != 0) return;
	char *line = data;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		trim_whiskers(line);
		// the markdown list is wrapped in ``` fences; those are not package names.
		if (*line && !begins_with(line, "```")) meow_map_put(m, line, (void *)1);
		if (!nl) break;
		line = nl + 1;
	}
	free(data);
}

static void malware_load(config *c) {
	g_malware_list = new_meow_map(4096);
	malware_load_url(c, MALWARE_URL, g_malware_list);
	g_malware_state = 1;
}

int is_aur_malware(config *c, const char *name) {
	if (g_malware_state == 0) malware_load(c);
	if (g_malware_state == 1 && meow_map_has(g_malware_list, name)) return 1;
	return 0;
}

static void print_aur_pkg(config *c, json *r) {
	const char *name = json_str(json_get(r, "Name"));
	if (!name) return;
	const char *ver = json_str(json_get(r, "Version"));
	const char *desc = json_str(json_get(r, "Description"));
	json *ood = json_get(r, "OutOfDate");
	json *votes = json_get(r, "NumVotes");
	json *pop = json_get(r, "Popularity");
	int installed = find_local_pkg(name) != NULL;
	int bad = is_aur_malware(c, name);
	printf("%saur/%s %s%s%s%s%s", col_magenta(), name, col_reset(), col_bold(), ver ? ver : "", col_reset(),
	       installed ? " [installed]" : "");
	if (bad) printf(" %s[MALWARE]%s", col_red(), col_reset());
	if (ood && ood->type != J_NULL) printf(" (out-of-date)");
	if (votes && votes->type == J_NUM) printf(" [%lld votes]", (long long)votes->num);
	printf("\n");
	if (desc) printf("    %s\n", desc);
	(void)pop;
}

static meow_map *repo_name_set(void) {
	meow_map *m = new_meow_map(1 << 16);
	int i;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		if (g_repo_pkgs[i]->name) meow_map_put(m, g_repo_pkgs[i]->name, g_repo_pkgs[i]);
	}
	return m;
}

// AUR RPC go brrr. json in, package names out.
int search_aur(config *c, const char *term, int quiet) {
	if (!aur_is_on(c)) return -1;
	char *enc = url_encode(term);
	char url[4600];
	snprintf(url, sizeof url, "%s/rpc/v5/search/%s", c->aurbase, enc);
	free(enc);
	char *data;
	long len;
	if (download_memory(c, url, &data, &len) != 0) {
		error("failed to query the AUR");
		return -1;
	}
	json *root = json_parse(data, len);
	free(data);
	if (!root) {
		error("invalid response from the AUR");
		return -1;
	}
	meow_map *repos = repo_name_set();
	json *results = json_get(root, "results");
	int count = 0;
	json *r;
	for (r = results ? results->child : NULL; r; r = r->next) {
		const char *name = json_str(json_get(r, "Name"));
		if (name && meow_map_has(repos, name)) continue;
		print_aur_pkg(c, r);
		count++;
	}
	meow_map_free(repos);
	json_free(root);
	if (count == 0 && !quiet) msg("no AUR packages found matching '%s'", term);
	return count;
}

static int search_aur_multi_core(config *c, const char **terms, int n, int check) {
	if (check && !aur_is_on(c)) return -1;
	if (check && n == 1) return search_aur(c, terms[0], 0);
	json **roots = gimme_zeroed_mem(n, sizeof *roots);
	meow_list *sets = gimme_zeroed_mem(n, sizeof *sets);
	int i;
	int ok = 1;
	for (i = 0; i < n; i++) {
		char *enc = url_encode(terms[i]);
		char url[4600];
		snprintf(url, sizeof url, "%s/rpc/v5/search/%s", c->aurbase, enc);
		free(enc);
		char *data;
		long len;
		if (download_memory(c, url, &data, &len) != 0) {
			error("failed to query the AUR");
			ok = 0;
			break;
		}
		json *root = json_parse(data, len);
		free(data);
		if (!root) {
			error("invalid response from the AUR");
			ok = 0;
			break;
		}
		roots[i] = root;
		json *results = json_get(root, "results");
		json *r;
		for (r = results ? results->child : NULL; r; r = r->next) {
			const char *nm = json_str(json_get(r, "Name"));
			if (nm) meow_list_add(&sets[i], nm);
		}
	}
	int count = 0;
	if (ok) {
		meow_map *repos = repo_name_set();
		json *results0 = json_get(roots[0], "results");
		json *r;
		for (r = results0 ? results0->child : NULL; r; r = r->next) {
			const char *nm = json_str(json_get(r, "Name"));
			if (!nm) continue;
			if (meow_map_has(repos, nm)) continue;
			int inall = 1;
			for (i = 1; i < n && inall; i++) {
				if (!meow_list_has(&sets[i], nm)) inall = 0;
			}
			if (inall) {
				print_aur_pkg(c, r);
				count++;
			}
		}
		meow_map_free(repos);
		if (count == 0) msg("no AUR packages found matching the search terms");
	}
	for (i = 0; i < n; i++) {
		if (roots[i]) json_free(roots[i]);
		meow_list_free(&sets[i]);
	}
	free(roots);
	free(sets);
	return ok ? count : -1;
}

int search_aur_multi(config *c, const char **terms, int n) {
	return search_aur_multi_core(c, terms, n, 1);
}

int search_aur_any(config *c, const char **terms, int n) {
	return search_aur_multi_core(c, terms, n, 0);
}

int aur_info_thing(config *c, const char *name) {
	if (!aur_is_on(c)) return -1;
	char *enc = url_encode(name);
	char url[4600];
	snprintf(url, sizeof url, "%s/rpc/v5/info/%s", c->aurbase, enc);
	free(enc);
	char *data;
	long len;
	if (download_memory(c, url, &data, &len) != 0) {
		error("failed to query the AUR");
		return -1;
	}
	json *root = json_parse(data, len);
	free(data);
	if (!root) {
		error("invalid response from the AUR");
		return -1;
	}
	json *results = json_get(root, "results");
	int found = 0;
	json *r;
	for (r = results ? results->child : NULL; r; r = r->next) {
		const char *n = json_str(json_get(r, "Name"));
		if (!n) continue;
		int bad = is_aur_malware(c, n);
		printf("%saur/%s%s %s%s%s", col_magenta(), n, col_reset(), col_bold(),
		       json_str(json_get(r, "Version")) ? json_str(json_get(r, "Version")) : "", col_reset());
		if (bad) printf(" %s[MALWARE]%s", col_red(), col_reset());
		printf("\n");
		const char *v = json_str(json_get(r, "Version"));
		const char *d = json_str(json_get(r, "Description"));
		const char *u = json_str(json_get(r, "URL"));
		const char *m = json_str(json_get(r, "Maintainer"));
		json *votes = json_get(r, "NumVotes");
		json *pop = json_get(r, "Popularity");
		json *ood = json_get(r, "OutOfDate");
		if (v) printf("  Version         : %s\n", v);
		if (d) printf("  Description     : %s\n", d);
		if (u) printf("  URL             : %s\n", u);
		if (m) printf("  Maintainer      : %s\n", m);
		if (votes && votes->type == J_NUM) printf("  Votes           : %lld\n", (long long)votes->num);
		if (pop && pop->type == J_NUM) printf("  Popularity      : %.2f\n", pop->num);
		if (ood && ood->type != J_NULL) printf("  Out-of-date     : yes\n");
		pkg *l = find_local_pkg(n);
		if (l) printf("  Installed       : %s\n", l->version);
		printf("\n");
		found = 1;
	}
	json_free(root);
	if (!found) {
		error("AUR package '%s' was not found", name);
		return -1;
	}
	return 0;
}

static int extract_snapshot(const char *tarball, const char *dir) {
	meow_reader *r = open_any_reader(tarball);
	if (!r) return -1;
	tar_walker t;
	tar_init(&t, r);
	tar_thing e;
	while (tar_next(&t, &e) > 0) {
		char clean[4096];
		if (tar_safe_path(e.name, clean, sizeof clean) != 0) {
			tar_skip(&t);
			continue;
		}
		char *slash = strchr(clean, '/');
		const char *sub = slash ? slash + 1 : clean;
		if (!*sub) {
			tar_skip(&t);
			continue;
		}
		char dest[4600];
		snprintf(dest, sizeof dest, "%s/%s", dir, sub);
		if (e.type == '5') {
			make_dirs_go_brrr(dest, e.mode & 07777);
			tar_skip(&t);
		} else if (e.type == '0') {
			char tmpl[4600];
			int fd = temp_file_next_to(dest, tmpl, sizeof tmpl);
			if (fd < 0) {
				tar_skip(&t);
				continue;
			}
			fchmod(fd, e.mode & 0777);
			char buf[65536];
			long long remain = e.size;
			while (remain > 0) {
				long n = remain > (long long)sizeof buf ? (long long)sizeof buf : remain;
				long got = tar_read(&t, buf, n);
				if (got <= 0) break;
				long off = 0;
				while (off < got) {
					ssize_t w = write(fd, buf + off, got - off);
					if (w < 0) {
						if (errno == EINTR) continue;
						break;
					}
					off += w;
				}
				remain -= got;
			}
			if (close(fd) != 0 || rename(tmpl, dest) != 0) {
				unlink(tmpl);
			}
		} else {
			tar_skip(&t);
		}
	}
	close_reader(r);
	return 0;
}

static int makepkg_available(void) {
	return access("/usr/bin/makepkg", X_OK) == 0 || access("/bin/makepkg", X_OK) == 0 ||
	       access("/usr/local/bin/makepkg", X_OK) == 0;
}

static void build_dir_for(const char *user, char *out, size_t n) {
	if (user) {
		struct passwd *pw = getpwnam(user);
		if (pw && pw->pw_dir && *pw->pw_dir) {
			snprintf(out, n, "%s/.cache/nya/aur-build", pw->pw_dir);
			return;
		}
	}
	const char *home = getenv("HOME");
	if (home && *home) {
		snprintf(out, n, "%s/.cache/nya/aur-build", home);
		return;
	}
	snprintf(out, n, "/tmp/nya-aur-%ld", (long)geteuid());
}

static uid_t g_chown_uid;
static gid_t g_chown_gid;

static int chown_cb(const char *path, const struct stat *st, int type, struct FTW *ftw) {
	(void)st;
	(void)type;
	(void)ftw;
	chown(path, g_chown_uid, g_chown_gid);
	return 0;
}

static void chown_r(const char *path, uid_t uid, gid_t gid) {
	g_chown_uid = uid;
	g_chown_gid = gid;
	nftw(path, chown_cb, 32, FTW_PHYS);
}

static int latest_aur_version(config *c, const char *name, char *ver, size_t outsz) {
	if (!aur_is_on(c)) return 0;
	char *enc = url_encode(name);
	char url[4600];
	snprintf(url, sizeof url, "%s/rpc/v5/info/%s", c->aurbase, enc);
	free(enc);
	char *data;
	long len;
	if (download_memory(c, url, &data, &len) != 0) return -1;
	json *root = json_parse(data, len);
	free(data);
	if (!root) return -1;
	json *results = json_get(root, "results");
	int found = 0;
	json *r;
	for (r = results ? results->child : NULL; r; r = r->next) {
		const char *n = json_str(json_get(r, "Name"));
		if (n && strcmp(n, name) == 0) {
			const char *v = json_str(json_get(r, "Version"));
			if (ver) snprintf(ver, outsz, "%s", v ? v : "");
			found = 1;
			break;
		}
	}
	json_free(root);
	return found;
}

int aur_has_pkg(config *c, const char *name) {
	/* Keep the historical fallback: a transient query failure should not
	 * turn into a "package does not exist" error. */
	int r = latest_aur_version(c, name, NULL, 0);
	return r < 0 ? 1 : r;
}

static meow_list g_aur_building_meow;

static int aur_dep_already(const char *name) {
	int i;
	for (i = 0; i < g_aur_building_meow.n; i++) {
		if (strcmp(g_aur_building_meow.v[i], name) == 0) return 1;
	}
	return 0;
}

static int resolve_dep_name(const char *spec, char *out, size_t n) {
	const char *p = spec;
	while (*p && *p != '>' && *p != '<' && *p != '=' && *p != ' ' && *p != '\t') p++;
	size_t len = p - spec;
	if (len == 0 || len >= n) return -1;
	memcpy(out, spec, len);
	out[len] = '\0';
	return 0;
}

// makepkg is a diva. it refuses root, so we drop to SUDO_USER/DOAS_USER.
static int run_makepkg_thing(const char *dir, int root, const char *buser) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		chdir(dir);
		if (root && buser) {
			execlp("runuser", "runuser", "-u", buser, "--", "makepkg", "--nodeps", "--noconfirm", (char *)NULL);
		} else {
			execlp("makepkg", "makepkg", "--nodeps", "--noconfirm", (char *)NULL);
		}
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) break;
	}
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return -1;
	return 0;
}

static int fetch_aur_snapshot(config *c, const char *name, const char *dir, const char *tarball, int root, const char *buser) {
	if (is_a_file(tarball)) return 0;
	yeet_path(dir);
	make_dirs_go_brrr(dir, 0755);
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (pw) chown(dir, pw->pw_uid, pw->pw_gid);
	}
	char url[4600];
	snprintf(url, sizeof url, "%s/cgit/aur.git/snapshot/%s.tar.gz", c->aurbase, name);
	int dlrc = -1;
	int attempt;
	for (attempt = 0; attempt < 3; attempt++) {
		dlrc = download_url_thing(c, url, tarball);
		if (dlrc == 0) break;
		if (attempt < 2) sleep(2);
	}
	if (dlrc != 0) return -1;
	if (extract_snapshot(tarball, dir) != 0) return -1;
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (pw) chown_r(dir, pw->pw_uid, pw->pw_gid);
	}
	return 0;
}

// read PKGBUILD arrays, split repo deps from AUR deps, recurse like a gremlin.
static int resolve_aur_deps(config *c, const char *name) {
	if (!aur_is_on(c)) return -1;
	if (aur_dep_already(name)) return 0;

	int root = geteuid() == 0;
	const char *buser = root ? who_asked_for_this() : NULL;
	char build[4096];
	build_dir_for(buser, build, sizeof build);
	char dir[4300];
	snprintf(dir, sizeof dir, "%s/%s", build, name);
	char tarball[4400];
	snprintf(tarball, sizeof tarball, "%s/%s.tar.gz", dir, name);

	if (fetch_aur_snapshot(c, name, dir, tarball, root, buser) != 0) return -1;

	char pkgbuild[4400];
	snprintf(pkgbuild, sizeof pkgbuild, "%s/PKGBUILD", dir);
	if (!is_a_file(pkgbuild)) return -1;

	char cmd[8192];
	snprintf(cmd, sizeof cmd,
		"bash -c '. '%s' 2>/dev/null; "
		"for d in \"${depends[@]}\"; do echo \"D $d\"; done; "
		"for d in \"${makedepends[@]}\"; do echo \"M $d\"; done; "
		"for d in \"${checkdepends[@]}\"; do echo \"C $d\"; done; '",
		pkgbuild);
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;



	meow_list repodeps;
	memset(&repodeps, 0, sizeof repodeps);
	meow_list aurdeps;
	memset(&aurdeps, 0, sizeof aurdeps);
	char line[1024];
	while (fgets(line, sizeof line, fp)) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		if (line[0] == '\0') continue;
		char depname[256];
		if (resolve_dep_name(line + 2, depname, sizeof depname) != 0) continue;
		if (find_local_pkg(depname)) continue;
		if (aur_dep_already(depname)) continue;
		if (find_sync_pkg(depname)) {
			if (!meow_list_has(&repodeps, depname)) meow_list_add(&repodeps, depname);
		} else if (aur_has_pkg(c, depname)) {
			if (!meow_list_has(&aurdeps, depname)) meow_list_add(&aurdeps, depname);
		}
	}
	pclose(fp);

	if (repodeps.n > 0) {
		int i;
		for (i = 0; i < repodeps.n; i++) {
			info("Installing repo dependency %s for %s...", repodeps.v[i], name);
		}
		meow_txn dt;
		start_txn_thing(&dt, c);
		int rc = 0;
		if (plan_install(c, (const char **)repodeps.v, repodeps.n, &dt, NULL) != 0 || dt.nadd == 0) {
			rc = -1;
		} else {
			int i, k;
			for (i = 0; i < repodeps.n; i++) {
				dep_thing d;
				char dname[256];
				dname[0] = '\0';
				if (parse_dep_thing(repodeps.v[i], &d) == 0 && d.name) {
					snprintf(dname, sizeof dname, "%s", d.name);
					free_dep_thing(&d);
				}
				for (k = 0; k < dt.nadd; k++) {
					if (!dt.add[k]->is_dep && dt.add[k]->name && dname[0] && strcmp(dt.add[k]->name, dname) == 0) {
						dt.add[k]->is_dep = 1;
						dt.add[k]->reason = 1;
					}
				}
			}
			int saved = g_yolo_mode;
			g_yolo_mode = 1;
			rc = send_it(c, &dt, 0);
			g_yolo_mode = saved;
		}
		free_txn_thing(&dt);
		meow_list_free(&repodeps);
		if (rc != 0) return -1;
	} else {
		meow_list_free(&repodeps);
	}

	int i;
	for (i = 0; i < aurdeps.n; i++) {
		info("Resolving AUR dependency %s for %s...", aurdeps.v[i], name);
		resolve_and_build_aur(c, aurdeps.v[i]);
	}
	meow_list_free(&aurdeps);
	return 0;
}

int resolve_and_build_aur(config *c, const char *name) {
	if (!aur_is_on(c)) return -1;
	if (aur_dep_already(name)) return 0;
	if (find_local_pkg(name)) return 0;
	if (find_sync_pkg(name)) return 0;
	if (!aur_has_pkg(c, name)) return 0;

	int root = geteuid() == 0;
	const char *buser = root ? who_asked_for_this() : NULL;
	char build[4096];
	build_dir_for(buser, build, sizeof build);
	char dir[4300];
	snprintf(dir, sizeof dir, "%s/%s", build, name);
	char tarball[4400];
	snprintf(tarball, sizeof tarball, "%s/%s.tar.gz", dir, name);

	meow_list_add(&g_aur_building_meow, name);

	if (fetch_aur_snapshot(c, name, dir, tarball, root, buser) != 0) {
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}

	if (resolve_aur_deps(c, name) != 0) {
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}

	info("Building %s with makepkg...", name);
	if (run_makepkg_thing(dir, root, buser) != 0) {
		error("failed to build %s", name);
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}

	DIR *d = opendir(dir);
	if (!d) {
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}
	struct dirent *de;
	char found[4400] = "";
	char fallback[4400] = "";
	char pf[96];
	snprintf(pf, sizeof pf, "%s-", name);
	char dbg[128];
	snprintf(dbg, sizeof dbg, "%s-debug-", name);
	while ((de = readdir(d)) != NULL) {
		if (!(ends_with(de->d_name, ".pkg.tar.zst") || ends_with(de->d_name, ".pkg.tar.xz") ||
		      ends_with(de->d_name, ".pkg.tar.gz") || ends_with(de->d_name, ".pkg.tar")))
			continue;
		if (fallback[0] == '\0') snprintf(fallback, sizeof fallback, "%s/%s", dir, de->d_name);
		if (begins_with(de->d_name, dbg)) continue;
		if (begins_with(de->d_name, pf) && found[0] == '\0') {
			snprintf(found, sizeof found, "%s/%s", dir, de->d_name);
		}
	}
	closedir(d);
	if (found[0] == '\0') snprintf(found, sizeof found, "%s", fallback);
	if (found[0] == '\0') {
		error("makepkg finished but no package file was produced for %s", name);
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}
	info("Installing AUR dependency %s...", name);
	if (install_one_file(c, found) != 0) {
		error("failed to install built package %s", name);
		int i;
		for (i = 0; i < g_aur_building_meow.n; i++) {
			if (strcmp(g_aur_building_meow.v[i], name) == 0) {
				g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
				g_aur_building_meow.n--;
				break;
			}
		}
		return -1;
	}
	int i;
	for (i = 0; i < g_aur_building_meow.n; i++) {
		if (strcmp(g_aur_building_meow.v[i], name) == 0) {
			g_aur_building_meow.v[i] = g_aur_building_meow.v[g_aur_building_meow.n - 1];
			g_aur_building_meow.n--;
			break;
		}
	}
	return 0;
}

// cached build? reuse it. otherwise snapshot, makepkg, sniff tarball, install.
static int build_install_aur_version(config *c, const char *name, const char *known_ver, meow_txn *t) {
	if (!aur_is_on(c)) return -1;
	if (is_aur_malware(c, name)) {
		error("refusing to install '%s': listed as a compromised AUR package (" MALWARE_INFO_URL ")", name);
		return -1;
	}
	char want_ver[512] = "";
	int lookup = 0;
	if (known_ver && *known_ver) {
		snprintf(want_ver, sizeof want_ver, "%s", known_ver);
	} else {
		lookup = latest_aur_version(c, name, want_ver, sizeof want_ver);
		if (lookup == 0) {
			warn("%s: not found in the AUR", name);
			return -1;
		}
		if (lookup < 0) warn("%s: could not query the AUR; using a cached build if available", name);
	}
	if (!makepkg_available()) {
		error("makepkg not found; install base-devel to build AUR packages");
		return -1;
	}
	int root = geteuid() == 0;
	const char *buser = root ? who_asked_for_this() : NULL;
	if (root && !buser) {
		error("cannot run makepkg as root; run 'nya aur install %s' without sudo/doas", name);
		return -1;
	}
	char build[4096];
	build_dir_for(buser, build, sizeof build);
	make_dirs_go_brrr(build, 0755);
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (pw) chown(build, pw->pw_uid, pw->pw_gid);
	}
	char dir[4300];
	snprintf(dir, sizeof dir, "%s/%s", build, name);
	pkg *cached = NULL;
	pkg *cached_fallback = NULL;
	if (!g_no_cache && is_a_folder(dir)) {
		DIR *cd = opendir(dir);
		if (cd) {
			struct dirent *de;
			char dbg[128];
			snprintf(dbg, sizeof dbg, "%s-debug-", name);
			while ((de = readdir(cd)) != NULL) {
				if (!(ends_with(de->d_name, ".pkg.tar.zst") || ends_with(de->d_name, ".pkg.tar.xz") ||
				      ends_with(de->d_name, ".pkg.tar.gz") || ends_with(de->d_name, ".pkg.tar")))
					continue;
				if (begins_with(de->d_name, dbg)) continue;
				char cand[4400];
				snprintf(cand, sizeof cand, "%s/%s", dir, de->d_name);
				pkg *pc = new_meowpkg("aur");
				pc->filename = dupe_string(cand);
				if (sniff_pkg_archive(c, cand, pc) == 0) {
					int version_ok = want_ver[0] && pc->version && strcmp(pc->version, want_ver) == 0;
					if (version_ok) {
						free_meowpkg(cached);
						cached = pc;
						break;
					}
					if (!cached_fallback) cached_fallback = pc;
					else free_meowpkg(pc);
				} else {
					free_meowpkg(pc);
				}
			}
			closedir(cd);
		}
	}
	if (!cached && !want_ver[0] && cached_fallback) {
		cached = cached_fallback;
		cached_fallback = NULL;
	}
	free_meowpkg(cached_fallback);
	if (cached) {
		info("Reusing cached AUR package %s-%s", cached->name, cached->version);
		txn_add_thing(t, cached);
		return 0;
	}
	yeet_path(dir);
	make_dirs_go_brrr(dir, 0755);
	char url[4600];
	snprintf(url, sizeof url, "%s/cgit/aur.git/snapshot/%s.tar.gz", c->aurbase, name);
	char tarball[4400];
	snprintf(tarball, sizeof tarball, "%s/%s.tar.gz", dir, name);
	info("Downloading AUR snapshot for %s...", name);
	int dlrc = -1;
	int attempt;
	for (attempt = 0; attempt < 3; attempt++) {
		dlrc = download_url_thing(c, url, tarball);
		if (dlrc == 0) break;
		if (attempt < 2) {
			warn("AUR snapshot download failed, retrying...");
			sleep(2);
		}
	}
	if (dlrc != 0) {
		error("failed to download AUR snapshot for %s", name);
		return -1;
	}
	if (extract_snapshot(tarball, dir) != 0) {
		error("failed to extract AUR snapshot for %s", name);
		return -1;
	}
	char pkgbuild[4400];
	snprintf(pkgbuild, sizeof pkgbuild, "%s/PKGBUILD", dir);
	if (!is_a_file(pkgbuild)) {
		error("no PKGBUILD found in AUR snapshot for %s", name);
		return -1;
	}
	info("Resolving AUR dependencies for %s...", name);
	resolve_aur_deps(c, name);
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (!pw) {
			error("cannot drop to user '%s' to run makepkg", buser);
			return -1;
		}
		chown_r(dir, pw->pw_uid, pw->pw_gid);
	}
	info("Building %s with makepkg...", name);
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		chdir(dir);
		if (root && buser) {
			execlp("runuser", "runuser", "-u", buser, "--", "makepkg", "--nodeps", "--noconfirm", (char *)NULL);
		} else {
			execlp("makepkg", "makepkg", "--nodeps", "--noconfirm", (char *)NULL);
		}
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) break;
	}
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		error("failed to build %s (check for missing dependencies, possibly other AUR packages)", name);
		return -1;
	}
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *de;
	char found[4400] = "";
	char fallback[4400] = "";
	char pf[96];
	snprintf(pf, sizeof pf, "%s-", name);
	char dbg[128];
	snprintf(dbg, sizeof dbg, "%s-debug-", name);
	while ((de = readdir(d)) != NULL) {
		if (!(ends_with(de->d_name, ".pkg.tar.zst") || ends_with(de->d_name, ".pkg.tar.xz") ||
		      ends_with(de->d_name, ".pkg.tar.gz") || ends_with(de->d_name, ".pkg.tar"))) {
			continue;
		}
		if (fallback[0] == '\0') snprintf(fallback, sizeof fallback, "%s/%s", dir, de->d_name);
		if (begins_with(de->d_name, dbg)) continue;
		if (begins_with(de->d_name, pf) && found[0] == '\0') {
			snprintf(found, sizeof found, "%s/%s", dir, de->d_name);
		}
	}
	closedir(d);
	if (found[0] == '\0') snprintf(found, sizeof found, "%s", fallback);
	if (found[0] == '\0') {
		error("makepkg finished but no package file was produced for %s", name);
		return -1;
	}
	pkg *p = new_meowpkg("aur");
	p->filename = dupe_string(found);
	if (sniff_pkg_archive(c, found, p) != 0) {
		free_meowpkg(p);
		return -1;
	}
	info("Built %s-%s mreow~", p->name, p->version);
	txn_add_thing(t, p);
	return 0;
}

int build_install_aur(config *c, const char *name, meow_txn *t) {
	return build_install_aur_version(c, name, NULL, t);
}

static int aur_name_is_ignored(config *c, const char *name) {
	int i;
	for (i = 0; i < c->ignorepkg.n; i++) {
		if (fnmatch(c->ignorepkg.v[i], name, 0) == 0) return 1;
	}
	return 0;
}

// foreign packages = not in repos. ask AUR if they have newer versions, then build them.
int update_aur_stuff(config *c, meow_txn *t) {
	if (!c->aur) return 0;
	meow_list foreign;
	memset(&foreign, 0, sizeof foreign);
	int i;
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (!l->name) continue;
		if (l->is_host) continue;
		if (l->is_url) continue;
		if (find_sync_pkg(l->name)) continue;
		int seen = 0;
		int fj;
		for (fj = 0; fj < foreign.n; fj++) {
			if (strcmp(foreign.v[fj], l->name) == 0) { seen = 1; break; }
		}
		if (!seen) meow_list_add(&foreign, l->name);
	}
	if (foreign.n == 0) {
		meow_list_free(&foreign);
		return 0;
	}
	info("checking for AUR updates for %d foreign package(s)", foreign.n);
	int updated = 0;
	int nfound = 0;
	meow_list tobuild;
	memset(&tobuild, 0, sizeof tobuild);
	meow_list buildver;
	memset(&buildver, 0, sizeof buildver);
	const int batch = 100;
	int b;
	for (b = 0; b < foreign.n; b += batch) {
		int hi = b + batch;
		if (hi > foreign.n) hi = foreign.n;
		char url[24000];
		int off = sprintf(url, "%s/rpc/v5/info?", c->aurbase);
		int j;
		for (j = b; j < hi && off < (int)sizeof url - 64; j++) {
			char *enc = url_encode(foreign.v[j]);
			off += sprintf(url + off, "%sarg[]=%s", j == b ? "" : "&", enc);
			free(enc);
		}
		char *data;
		long len;
		if (download_memory(c, url, &data, &len) != 0) {
			warn("failed to query the AUR for updates");
			break;
		}
		json *root = json_parse(data, len);
		free(data);
		if (!root) {
			warn("invalid response from the AUR");
			break;
		}
		json *results = json_get(root, "results");
		json *r;
		for (r = results ? results->child : NULL; r; r = r->next) {
			const char *n = json_str(json_get(r, "Name"));
			const char *v = json_str(json_get(r, "Version"));
			if (!n || !v) continue;
			nfound++;
			pkg *l = find_local_pkg(n);
			if (!l || !l->version) continue;
			if (version_fight(v, l->version) <= 0) continue;
			if (aur_name_is_ignored(c, n)) {
				warn("%s: ignoring AUR upgrade (%s => %s)", n, l->version, v);
				continue;
			}
			if (meow_list_has(&c->holdpkg, n)) {
				if (!ask_yes_no("%s-%s: upgrade? ", n, v)) {
					warn("%s: ignoring AUR upgrade (holdpkg)", n);
					continue;
				}
			}
			if (is_aur_malware(c, n)) {
				warn("%s: skipping upgrade: listed as a compromised AUR package (" MALWARE_INFO_URL ")", n);
				continue;
			}
			printf("%saur/%s%s %s%s%s -> %s%s%s\n", col_magenta(), n, col_reset(),
			       col_bold(), l->version, col_reset(), col_green(), v, col_reset());
			if (!meow_list_has(&tobuild, n)) {
				meow_list_add(&tobuild, n);
				meow_list_add(&buildver, v);
			}
			updated++;
		}
		json_free(root);
	}
	if (tobuild.n > 0) {
		int root = geteuid() == 0;
		const char *buser = root ? who_asked_for_this() : NULL;
		char build[4096];
		build_dir_for(buser, build, sizeof build);
		make_dirs_go_brrr(build, 0755);
		if (root && buser) {
			struct passwd *pw = getpwnam(buser);
			if (pw) chown(build, pw->pw_uid, pw->pw_gid);
		}
		download_job *jobs = gimme_zeroed_mem(tobuild.n, sizeof *jobs);
		char **tarballs = gimme_zeroed_mem(tobuild.n, sizeof *tarballs);
		char **dirs = gimme_zeroed_mem(tobuild.n, sizeof *dirs);
		int i;
		for (i = 0; i < tobuild.n; i++) {
			char d[4300];
			snprintf(d, sizeof d, "%s/%s", build, tobuild.v[i]);
			dirs[i] = dupe_string(d);
			char tb[4400];
			snprintf(tb, sizeof tb, "%s/%s.tar.gz", d, tobuild.v[i]);
			tarballs[i] = dupe_string(tb);
			make_dirs_go_brrr(d, 0755);
			if (root && buser) {
				struct passwd *pw = getpwnam(buser);
				if (pw) chown(d, pw->pw_uid, pw->pw_gid);
			}
			if (!g_no_cache && is_a_file(tb)) {
				jobs[i].ok = 1;
				continue;
			}
			jobs[i].dest = dupe_string(tb);
			jobs[i].urls = gimme_zeroed_mem(1, sizeof(char *));
			char url[4600];
			snprintf(url, sizeof url, "%s/cgit/aur.git/snapshot/%s.tar.gz", c->aurbase, tobuild.v[i]);
			jobs[i].urls[0] = dupe_string(url);
			jobs[i].nurls = 1;
		}
		download_many(c, jobs, tobuild.n);
		for (i = 0; i < tobuild.n; i++) {
			if (!jobs[i].ok && !is_a_file(tarballs[i])) {
				error("failed to download AUR snapshot for %s", tobuild.v[i]);
				meow_list_free(&tobuild);
				meow_list_free(&buildver);
				meow_list_free(&foreign);
				free(tarballs); free(dirs); free(jobs);
				return -1;
			}
		}
		for (i = 0; i < tobuild.n; i++) {
			free(tarballs[i]);
			free(dirs[i]);
			if (jobs[i].dest) free((char *)jobs[i].dest);
			if (jobs[i].urls) {
				int j;
				for (j = 0; j < jobs[i].nurls; j++) free(jobs[i].urls[j]);
				free(jobs[i].urls);
			}
		}
		free(tarballs);
		free(dirs);
		free(jobs);
		for (i = 0; i < tobuild.n; i++) {
			if (build_install_aur_version(c, tobuild.v[i], i < buildver.n ? buildver.v[i] : NULL, t) != 0) {
				meow_list_free(&tobuild);
				meow_list_free(&buildver);
				meow_list_free(&foreign);
				return -1;
			}
		}
	}
	meow_list_free(&tobuild);
	meow_list_free(&buildver);
	meow_list_free(&foreign);
	if (updated == 0 && nfound > 0) msg("no AUR updates available mreow~");
	return 0;
}
