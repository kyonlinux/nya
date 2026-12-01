// hosts.c — recipes from git, built locally. basically AUR but with a different hat.
// clone -> instructions -> staged install -> bundle or single file -> icons -> db.

#include "nya.h"
#include <pwd.h>

typedef struct host_cookbook {
	char *repo;
	char *folder;
	meow_list instructions;
	char *binary;
	char *version;
	char *desc;
	char *app;
	meow_list dependencies;
	char fp[65];
} host_cookbook;

static void free_host_cookbook(host_cookbook *r) {
	free(r->repo);
	free(r->folder);
	free(r->binary);
	free(r->version);
	free(r->desc);
	free(r->app);
	meow_list_free(&r->instructions);
	meow_list_free(&r->dependencies);
	memset(r, 0, sizeof *r);
}

static void set_host_cookbook_field(host_cookbook *r, const char *sec, const char *line) {
	if (strcmp(sec, "repo") == 0) {
		free(r->repo);
		r->repo = dupe_string(line);
	} else if (strcmp(sec, "folder") == 0) {
		free(r->folder);
		r->folder = dupe_string(line);
	} else if (strcmp(sec, "binary") == 0) {
		free(r->binary);
		r->binary = dupe_string(line);
	} else if (strcmp(sec, "version") == 0) {
		free(r->version);
		r->version = dupe_string(line);
	} else if (strcmp(sec, "desc") == 0) {
		free(r->desc);
		r->desc = dupe_string(line);
	} else if (strcmp(sec, "instructions") == 0) {
		if (*line) meow_list_add(&r->instructions, line);
	} else if (strcmp(sec, "app") == 0) {
		free(r->app);
		r->app = dupe_string(line);
	} else if (strcmp(sec, "dependencies") == 0) {
		if (*line) meow_list_add(&r->dependencies, line);
	}
}

static int parse_host_cookbook(const char *data, host_cookbook *r) {
	char *copy = dupe_string(data);
	char *line = copy;
	char *sec = NULL;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *s = trim_whiskers(line);
		if (*s && *s != '#') {
			if (*s == '[') {
				char *end = strchr(s + 1, ']');
				if (end) {
					*end = '\0';
					sec = s + 1;
				}
			} else if (sec) {
				set_host_cookbook_field(r, sec, s);
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	free(copy);
	return r->repo ? 0 : -1;
}

typedef struct host_index_thing {
	char *name;
	char *file;
	char *desc;
	char *version;
} host_index_thing;

static void free_host_entries(host_index_thing *e, int n) {
	if (!e) return;
	int i;
	for (i = 0; i < n; i++) {
		free(e[i].name);
		free(e[i].file);
		free(e[i].desc);
		free(e[i].version);
	}
	free(e);
}

static int parse_host_index(const char *data, host_index_thing **out, int *nout) {
	char *copy = dupe_string(data);
	char *line = copy;
	char *sec = NULL;
	host_index_thing *entries = NULL;
	int n = 0;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *s = trim_whiskers(line);
		if (*s && *s != '#') {
			if (*s == '[') {
				char *end = strchr(s + 1, ']');
				if (end) {
					*end = '\0';
					sec = trim_whiskers(s + 1);
					entries = grow_mem(entries, (n + 1) * sizeof *entries);
					memset(&entries[n], 0, sizeof entries[n]);
					entries[n].name = dupe_string(sec);
					n++;
				}
			} else if (sec) {
				char *eq = strchr(s, '=');
				if (eq) {
					*eq = '\0';
					char *k = trim_whiskers(s);
					char *v = trim_whiskers(eq + 1);
					host_index_thing *e = &entries[n - 1];
					if (same_ignoring_case(k, "file")) {
						free(e->file);
						e->file = dupe_string(v);
					} else if (same_ignoring_case(k, "desc")) {
						free(e->desc);
						e->desc = dupe_string(v);
					} else if (same_ignoring_case(k, "version")) {
						free(e->version);
						e->version = dupe_string(v);
					}
				}
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	free(copy);
	*out = entries;
	*nout = n;
	return n > 0 ? 0 : -1;
}

static int load_host_index(config *c, host_index_thing **out, int *nout) {
	*out = NULL;
	*nout = 0;
	if (!c->hostsrepo || !*c->hostsrepo) return -1;
	char *data = NULL;
	if (is_a_folder(c->hostsrepo)) {
		char p[4600];
		snprintf(p, sizeof p, "%s/packages.info", c->hostsrepo);
		if (!is_a_file(p)) return -1;
		data = slurp_file(p, NULL);
	} else {
		char url[4600];
		snprintf(url, sizeof url, "%s/packages.info", c->hostsrepo);
		long len = 0;
		if (download_memory(c, url, &data, &len) != 0) return -1;
	}
	if (!data) return -1;
	int rc = parse_host_index(data, out, nout);
	free(data);
	return rc;
}

static const char *host_index_filename(host_index_thing *e, int n, const char *name) {
	int i;
	for (i = 0; i < n; i++) {
		if (e[i].name && strcmp(e[i].name, name) == 0 && e[i].file) return e[i].file;
	}
	return NULL;
}

// recipes can be local dirs or URLs. fingerprint them so updates know when to rebuild.
static int fetch_host_cookbook(config *c, const char *name, host_cookbook *r, int quiet) {
	if (!c->hostsrepo || !*c->hostsrepo) {
		if (!quiet) error("no hosts repo configured (set 'hostsrepo = <url>' in %s)", c->path);
		return -1;
	}

	char fbuf[512];
	const char *fname = name;
	host_index_thing *idx = NULL;
	int nidx = 0;
	if (load_host_index(c, &idx, &nidx) == 0) {
		const char *f = host_index_filename(idx, nidx, name);
		if (f) {
			snprintf(fbuf, sizeof fbuf, "%s", f);
			fname = fbuf;
		}
	}
	free_host_entries(idx, nidx);
	if (is_a_folder(c->hostsrepo)) {
		char path[4600];
		snprintf(path, sizeof path, "%s/%s", c->hostsrepo, fname);
		if (!is_a_file(path)) {
			if (!quiet) error("host '%s' not found in %s", name, c->hostsrepo);
			return -1;
		}
		char *data = slurp_file(path, NULL);
		if (!data) {
			if (!quiet) error("failed to read recipe for '%s'", name);
			return -1;
		}
		hashy_buffer(data, strlen(data), r->fp);
		int rc = parse_host_cookbook(data, r);
		free(data);
		if (rc != 0 && !quiet) error("invalid recipe for host '%s' (missing [repo])", name);
		return rc;
	}
	char url[4600];
	snprintf(url, sizeof url, "%s/%s", c->hostsrepo, fname);
	char tmp[4400];
	snprintf(tmp, sizeof tmp, "/tmp/nya-host-%ld-%s", (long)getpid(), name);
	if (!quiet) info("Fetching recipe for %s...", name);
	if ((quiet ? download_url_quiet : download_url_thing)(c, url, tmp) != 0) {
		unlink(tmp);
		if (!quiet) error("failed to fetch recipe for host '%s'", name);
		return -1;
	}
	char *data = slurp_file(tmp, NULL);
	unlink(tmp);
	if (!data) {
		if (!quiet) error("failed to read recipe for '%s'", name);
		return -1;
	}
	hashy_buffer(data, strlen(data), r->fp);
	int rc = parse_host_cookbook(data, r);
	free(data);
	if (rc != 0 && !quiet) error("invalid recipe for host '%s' (missing [repo])", name);
	return rc;
}

static int host_name_is_safe(const char *s) {
	if (!s || !*s || s[0] == '.' || strchr(s, '/')) return 0;
	const char *p;
	for (p = s; *p; p++) {
		unsigned char ch = *p;
		if (!(isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '+' || ch == '@')) return 0;
	}
	return 1;
}

static void folder_from_url(const char *url, char *out, size_t n) {
	const char *base = strrchr(url, '/');
	base = base ? base + 1 : url;
	snprintf(out, n, "%s", base);
	char *q = strchr(out, '?');
	if (q) *q = '\0';
	q = strchr(out, '#');
	if (q) *q = '\0';
	size_t l = strlen(out);
	if (l > 4 && strcmp(out + l - 4, ".git") == 0) out[l - 4] = '\0';
}

static int run_argv_as(const char *user, const char *cwd, char *const argv[]) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		if (cwd && chdir(cwd) != 0) _exit(127);
		if (user) {
			int n = 0;
			while (argv[n]) n++;
			char **args = gimme_zeroed_mem(n + 5, sizeof *args);
			args[0] = (char *)"runuser";
			args[1] = (char *)"-u";
			args[2] = (char *)user;
			args[3] = (char *)"--";
			int i;
			for (i = 0; i <= n; i++) args[i + 4] = argv[i];
			execvp("runuser", args);
			free(args);
		} else {
			execvp(argv[0], argv);
		}
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) return -1;
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return -1;
}

static char *shq(const char *s) {
	size_t n = strlen(s);
	char *out = gimme_mem(n * 4 + 3);
	char *p = out;
	*p++ = '\'';
	const char *c;
	for (c = s; *c; c++) {
		if (*c == '\'') {
			*p++ = '\'';
			*p++ = '\\';
			*p++ = '\'';
			*p++ = '\'';
		} else {
			*p++ = *c;
		}
	}
	*p++ = '\'';
	*p = '\0';
	return out;
}



static char *expand_sudobin(const char *line, const char *sudobin) {
	const char *tok = "$SUDOBIN";
	size_t tokl = strlen(tok);
	char *q = shq(sudobin);
	size_t ql = strlen(q);
	int occ = 0;
	const char *p = line;
	while ((p = strstr(p, tok)) != NULL) {
		occ++;
		p += tokl;
	}
	if (occ == 0) {
		free(q);
		return dupe_string(line);
	}
	size_t n = strlen(line) + (size_t)occ * (ql - tokl) + 1;
	char *out = gimme_mem(n);
	char *w = out;
	p = line;
	const char *prev = line;
	while ((p = strstr(p, tok)) != NULL) {
		size_t pre = (size_t)(p - prev);
		memcpy(w, prev, pre);
		w += pre;
		memcpy(w, q, ql);
		w += ql;
		p += tokl;
		prev = p;
	}
	strcpy(w, prev);
	free(q);
	return out;
}

static int run_sh_as(const char *user, const char *cwd, const char *cmd, int quiet) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		if (cwd && chdir(cwd) != 0) _exit(127);
		if (quiet) {
			int devnull = open("/dev/null", O_WRONLY);
			if (devnull >= 0) {
				dup2(devnull, STDOUT_FILENO);
				dup2(devnull, STDERR_FILENO);
				close(devnull);
			}
		}
		if (user) execlp("runuser", "runuser", "-u", user, "--", "sh", "-c", cmd, (char *)NULL);
		else execlp("sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) return -1;
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return -1;
}

static void host_build_dir_thing(const char *user, char *out, size_t n) {
	const char *home = NULL;
	if (user) {
		struct passwd *pw = getpwnam(user);
		if (pw && pw->pw_dir && *pw->pw_dir) home = pw->pw_dir;
	}
	if (!home) home = getenv("HOME");
	if (home && *home) {
		snprintf(out, n, "%s/.cache/nya/hosts-build", home);
		return;
	}
	snprintf(out, n, "/tmp/nya-hosts-%ld", (long)geteuid());
}

static int is_elf(const char *path) {
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || !(st.st_mode & 0111)) return 0;
	int fd = open(path, O_RDONLY);
	if (fd < 0) return 0;
	char magic[4];
	ssize_t n = read(fd, magic, 4);
	close(fd);
	return n == 4 && memcmp(magic, "\x7f" "ELF", 4) == 0;
}

static const char *host_scan_dirs[] = {
	"build", "builddir", "release", "debug", "dist", "bin", "out",
	"target/release", "target/debug", "", NULL
};

static int host_detect_entry(const char *proj, const char *name, const char *folder,
                             char *out, size_t n) {
	meow_list found;
	memset(&found, 0, sizeof found);
	int i;
	for (i = 0; host_scan_dirs[i]; i++) {
		char d[4400];
		if (host_scan_dirs[i][0]) snprintf(d, sizeof d, "%s/%s", proj, host_scan_dirs[i]);
		else snprintf(d, sizeof d, "%s", proj);
		if (!is_a_folder(d)) continue;
		DIR *dp = opendir(d);
		if (!dp) continue;
		struct dirent *de;
		while ((de = readdir(dp)) != NULL) {
			if (de->d_name[0] == '.') continue;
			char p[4600];
			snprintf(p, sizeof p, "%s/%s", d, de->d_name);
			if (is_elf(p)) {
				char rel[4600];
				if (host_scan_dirs[i][0]) snprintf(rel, sizeof rel, "%s/%s", host_scan_dirs[i], de->d_name);
				else snprintf(rel, sizeof rel, "%s", de->d_name);
				meow_list_add(&found, rel);
			}
		}
		closedir(dp);
	}
	const char *pref[2];
	pref[0] = name;
	pref[1] = folder;
	int pi, k;
	for (pi = 0; pi < 2; pi++) {
		for (k = 0; k < found.n; k++) {
			const char *base = strrchr(found.v[k], '/');
			base = base ? base + 1 : found.v[k];
			if (strcmp(base, pref[pi]) == 0) {
				snprintf(out, n, "%s", found.v[k]);
				meow_list_free(&found);
				return 0;
			}
		}
	}
	if (found.n == 1) {
		snprintf(out, n, "%s", found.v[0]);
		meow_list_free(&found);
		return 0;
	}
	if (found.n > 1) error("multiple executables found in %s; add [binary] to the recipe", proj);
	else error("no executable found in %s; add [binary] to the recipe", proj);
	meow_list_free(&found);
	return -1;
}

static int has_runtime_artifacts(const char *dir, const char *entryname) {
	DIR *dp = opendir(dir);
	if (!dp) return 0;
	struct dirent *de;
	int has = 0;
	while ((de = readdir(dp)) != NULL) {
		if (de->d_name[0] == '.') continue;
		if (strcmp(de->d_name, entryname) == 0) continue;
		if (ends_with(de->d_name, ".so")) {
			has = 1;
			break;
		}
		char p[4600];
		snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (is_elf(p)) {
			has = 1;
			break;
		}
	}
	closedir(dp);
	return has;
}

static int is_host_junk(const char *base) {
	static const char *names[] = {
		"CMakeFiles", "CMakeCache.txt", "cmake_install.cmake",
		"compile_commands.json", "Makefile", "makefile", "GNUmakefile",
		"build.ninja", ".ninja_log", ".ninja_deps", ".git", ".github",
		".gitignore", "__pycache__", "CPackConfig.cmake", "CPackSourceConfig.cmake",
		NULL
	};
	static const char *exts[] = { ".o", ".a", ".cmake", ".ninja", ".pyc", ".pyo", ".so.debug", NULL };
	int i;
	for (i = 0; names[i]; i++) {
		if (strcmp(base, names[i]) == 0) return 1;
	}
	for (i = 0; exts[i]; i++) {
		if (ends_with(base, exts[i])) return 1;
	}
	return 0;
}

static int copy_file(const char *src, const char *dst, mode_t mode) {
	int in = open(src, O_RDONLY);
	if (in < 0) return -1;
	char tmpl[4300];
	int out = temp_file_next_to(dst, tmpl, sizeof tmpl);
	if (out < 0) {
		close(in);
		return -1;
	}
	fchmod(out, mode);
	char buf[65536];
	ssize_t got;
	while ((got = read(in, buf, sizeof buf)) > 0) {
		ssize_t off = 0;
		while (off < got) {
			ssize_t w = write(out, buf + off, got - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				close(in);
				close(out);
				unlink(tmpl);
				return -1;
			}
			off += w;
		}
	}
	close(in);
	if (got < 0 || close(out) != 0 || rename(tmpl, dst) != 0) {
		unlink(tmpl);
		return -1;
	}
	return 0;
}

static int merge_tree(config *c, const char *src, const char *root, pkg *p,
                      const char *relprefix, long long *total) {
	(void)c;
	DIR *dp = opendir(src);
	if (!dp) return -1;
	struct dirent *de;
	while ((de = readdir(dp)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		if (is_host_junk(de->d_name)) continue;
		char spath[4600];
		snprintf(spath, sizeof spath, "%s/%s", src, de->d_name);
		char rel[4600];
		if (relprefix[0]) snprintf(rel, sizeof rel, "%s/%s", relprefix, de->d_name);
		else snprintf(rel, sizeof rel, "%s", de->d_name);
		char dst[4600];
		snprintf(dst, sizeof dst, "%s/%s", root, rel);
		struct stat st;
		if (lstat(spath, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			make_dirs_go_brrr(dst, st.st_mode & 07777);
			char rp[4600];
			snprintf(rp, sizeof rp, "%s/", rel);
			if (!meow_list_has(&p->files, rp)) meow_list_add(&p->files, rp);
			merge_tree(c, spath, root, p, rel, total);
		} else if (S_ISLNK(st.st_mode)) {
			char target[4096];
			ssize_t tl = readlink(spath, target, sizeof target - 1);
			if (tl < 0) continue;
			target[tl] = '\0';
			unlink(dst);
			symlink(target, dst);
			if (!meow_list_has(&p->files, rel)) meow_list_add(&p->files, rel);
		} else if (S_ISREG(st.st_mode)) {
			char parent[4600];
			snprintf(parent, sizeof parent, "%s", dst);
			char *sl = strrchr(parent, '/');
			if (sl) {
				*sl = '\0';
				if (*parent) make_dirs_go_brrr(parent, 0755);
			}
			if (copy_file(spath, dst, st.st_mode & 07777) != 0) continue;
			*total += st.st_size;
			if (!meow_list_has(&p->files, rel)) meow_list_add(&p->files, rel);
		}
	}
	closedir(dp);
	return 0;
}

static int stage_dir_empty(const char *stage) {
	DIR *dp = opendir(stage);
	if (!dp) return 1;
	struct dirent *de;
	int n = 0;
	while ((de = readdir(dp)) != NULL) {
		if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) {
			n = 1;
			break;
		}
	}
	closedir(dp);
	return !n;
}

static int cmake_available(void) {
	return access("/usr/bin/cmake", X_OK) == 0 || access("/bin/cmake", X_OK) == 0 ||
	       access("/usr/local/bin/cmake", X_OK) == 0;
}

// try make install / cmake --install into a sandbox dir. if it fills up, we merge it.
static int host_try_staged(const char *buildroot, const char *proj, const char *folder,
                           const char *stage, const char *user) {
	char makefile[4400];
	snprintf(makefile, sizeof makefile, "%s/Makefile", proj);
	if (is_a_file(makefile)) {
		char *qstage = shq(stage);
		char *qf = shq(folder);
		char cmd[16384];
		snprintf(cmd, sizeof cmd, "cd %s && make -n install DESTDIR=%s >/dev/null 2>&1", qf, qstage);
		if (run_sh_as(user, buildroot, cmd, 1) == 0) {
			snprintf(cmd, sizeof cmd, "cd %s && DESTDIR=%s make install DESTDIR=%s >/dev/null 2>&1",
			         qf, qstage, qstage);
			if (run_sh_as(user, buildroot, cmd, 1) == 0 && !stage_dir_empty(stage)) {
				free(qstage);
				free(qf);
				return 1;
			}
			yeet_path(stage);
			make_dirs_go_brrr(stage, 0755);
		}
		free(qstage);
		free(qf);
	}
	if (cmake_available()) {
		static const char *dirs[] = { "build", "builddir", "cmake-build-release",
		                              "cmake-build-debug", "release", "debug", NULL };
		int i;
		for (i = 0; dirs[i]; i++) {
			char cache[4400];
			snprintf(cache, sizeof cache, "%s/%s/CMakeCache.txt", proj, dirs[i]);
			if (!is_a_file(cache)) continue;
			char *qstage = shq(stage);
			char *qf = shq(folder);
			char cmd[16384];
			snprintf(cmd, sizeof cmd, "cd %s && DESTDIR=%s cmake --install %s --prefix /usr >/dev/null 2>&1",
			         qf, qstage, dirs[i]);
			int rc = run_sh_as(user, buildroot, cmd, 1);
			free(qstage);
			free(qf);
			if (rc == 0 && !stage_dir_empty(stage)) return 1;
			yeet_path(stage);
			make_dirs_go_brrr(stage, 0755);
		}
	}
	return 0;
}

static int path_inside(const char *dir, const char *path) {
	size_t download_job = strlen(dir);
	if (strncmp(dir, path, download_job) != 0) return 0;
	return path[download_job] == '/' || path[download_job] == '\0';
}

static int size_dir_name(const char *name) {
	if (strcmp(name, "scalable") == 0) return 1;
	if (isdigit((unsigned char)name[0]) && strchr(name, 'x') && atoi(name) > 0) return 1;
	return 0;
}

static int host_install_icon_file(config *c, pkg *p, const char *src, long long *total) {

	char parent[4700];
	snprintf(parent, sizeof parent, "%s", src);
	char size[64] = "256x256";
	char *sl = strrchr(parent, '/');
	if (sl) {
		*sl = '\0';
		const char *pdir = strrchr(parent, '/');
		pdir = pdir ? pdir + 1 : parent;
		if (size_dir_name(pdir)) {
			snprintf(size, sizeof size, "%s", pdir);
		} else {
			char *sl2 = strrchr(parent, '/');
			if (sl2) {
				*sl2 = '\0';
				const char *gp = strrchr(parent, '/');
				gp = gp ? gp + 1 : parent;
				if (size_dir_name(gp)) snprintf(size, sizeof size, "%s", gp);
				else if (ends_with(src, ".svg")) snprintf(size, sizeof size, "scalable");
			} else if (ends_with(src, ".svg")) {
				snprintf(size, sizeof size, "scalable");
			}
		}
	}
	const char *base = strrchr(src, '/');
	base = base ? base + 1 : src;
	char dstdir[4400];
	snprintf(dstdir, sizeof dstdir, "%s/usr/share/icons/hicolor/%s/apps", c->rootdir, size);
	make_dirs_go_brrr(dstdir, 0755);
	char dst[4600];
	snprintf(dst, sizeof dst, "%s/%s", dstdir, base);
	if (is_a_file(dst)) return 0;
	if (copy_file(src, dst, 0644) != 0) return -1;
	struct stat st;
	if (stat(src, &st) == 0) *total += st.st_size;
	char rel[4600];
	snprintf(rel, sizeof rel, "usr/share/icons/hicolor/%s/apps/%s", size, base);
	if (!meow_list_has(&p->files, rel)) meow_list_add(&p->files, rel);
	return 0;
}

static void host_find_icon_name(config *c, pkg *p, const char *appdir, const char *iconname,
                                long long *total, int depth) {
	if (depth > 8) return;
	DIR *dp = opendir(appdir);
	if (!dp) return;
	struct dirent *de;
	while ((de = readdir(dp)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		if (is_host_junk(de->d_name)) continue;
		char p2[4600];
		snprintf(p2, sizeof p2, "%s/%s", appdir, de->d_name);
		struct stat st;
		if (lstat(p2, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			host_find_icon_name(c, p, p2, iconname, total, depth + 1);
			continue;
		}
		if (!S_ISREG(st.st_mode)) continue;
		char *dot = strrchr(de->d_name, '.');
		if (!dot) continue;
		size_t bl = dot - de->d_name;
		if (bl >= 512) bl = 511;
		char base[512];
		memcpy(base, de->d_name, bl);
		base[bl] = '\0';
		if (same_ignoring_case(base, iconname)) host_install_icon_file(c, p, p2, total);
	}
	closedir(dp);
}

static void host_scan_logos(config *c, pkg *p, const char *dir, const char *name,
                            const char *folder, int in_icon, long long *total, int depth) {
	if (depth > 8) return;
	static const char *namedirs[] = { "icons", "logo", "logos", "branding", NULL };
	static const char *imgexts[] = { ".png", ".svg", ".xpm", NULL };
	DIR *dp = opendir(dir);
	if (!dp) return;
	struct dirent *de;
	while ((de = readdir(dp)) != NULL) {
		if (de->d_name[0] == '.') continue;
		if (is_host_junk(de->d_name)) continue;
		if (strcmp(de->d_name, "third_party") == 0 || strcmp(de->d_name, "node_modules") == 0 ||
		    strcmp(de->d_name, "vendor") == 0) continue;
		char p2[4600];
		snprintf(p2, sizeof p2, "%s/%s", dir, de->d_name);
		struct stat st;
		if (lstat(p2, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			int sub = in_icon;
			int i;
			for (i = 0; namedirs[i]; i++) {
				if (same_ignoring_case(de->d_name, namedirs[i])) sub = 1;
			}
			host_scan_logos(c, p, p2, name, folder, sub, total, depth + 1);
			continue;
		}
		if (!S_ISREG(st.st_mode)) continue;
		const char *ext = strrchr(de->d_name, '.');
		if (!ext) continue;
		int is_img = 0;
		int i;
		for (i = 0; imgexts[i]; i++) {
			if (same_ignoring_case(ext, imgexts[i])) is_img = 1;
		}
		if (!is_img) continue;
		size_t bl = ext - de->d_name;
		if (bl >= 512) bl = 511;
		char base[512];
		memcpy(base, de->d_name, bl);
		base[bl] = '\0';
		if (in_icon || same_ignoring_case(base, name) || same_ignoring_case(base, folder) ||
		    same_ignoring_case(base, "logo") || same_ignoring_case(base, "icon")) {
			host_install_icon_file(c, p, p2, total);
		}
	}
	closedir(dp);
}

static void host_auto_logos(config *c, pkg *p, const char *proj, const char *name,
                             const char *folder, long long *total) {
	host_scan_logos(c, p, proj, name, folder, 0, total, 0);
}

// desktop file + icons so the app shows up in the menu like a real program.
static int host_app_menu(config *c, pkg *p, const char *proj, const char *name,
                         const char *appval, const char *bundlesrc, long long *total) {
	char val[512];
	snprintf(val, sizeof val, "%s", appval);
	while (begins_with(val, "./")) memmove(val, val + 2, strlen(val + 2) + 1);
	char appfull[4700];
	if (val[0] == '/') snprintf(appfull, sizeof appfull, "%s", val);
	else snprintf(appfull, sizeof appfull, "%s/%s", proj, val);
	char desktop[4700] = "";
	if (is_a_file(appfull)) {
		snprintf(desktop, sizeof desktop, "%s", appfull);
	} else if (is_a_folder(appfull)) {
		DIR *dp = opendir(appfull);
		if (!dp) {
			warn("[app] '%s' not found for host '%s'", appval, name);
			return 0;
		}
		struct dirent *de;
		char want[600];
		snprintf(want, sizeof want, "%s.desktop", name);
		while ((de = readdir(dp)) != NULL) {
			if (!ends_with(de->d_name, ".desktop")) continue;
			if (!desktop[0]) snprintf(desktop, sizeof desktop, "%s/%s", appfull, de->d_name);
			if (strcmp(de->d_name, want) == 0) {
				snprintf(desktop, sizeof desktop, "%s/%s", appfull, de->d_name);
				break;
			}
		}
		closedir(dp);
		if (!desktop[0]) {
			warn("no .desktop file found in [app] folder '%s' for host '%s'", appval, name);
			return 0;
		}
	} else {
		warn("[app] '%s' not found for host '%s'", appval, name);
		return 0;
	}
	char *slash = strrchr(desktop, '/');
	const char *base = slash ? slash + 1 : desktop;
	char appdir[4700];
	if (slash) snprintf(appdir, sizeof appdir, "%.*s", (int)(slash - desktop), desktop);
	else snprintf(appdir, sizeof appdir, "%s", desktop);
	char bundlebase[4400];
	snprintf(bundlebase, sizeof bundlebase, "%s/usr/lib/nya/%s", c->rootdir, name);
	char deskbundle[4700] = "";
	int merged = 0;
	if (bundlesrc[0] && path_inside(bundlesrc, appdir)) {

		snprintf(deskbundle, sizeof deskbundle, "%s/%s", bundlebase, desktop + strlen(bundlesrc) + 1);
		merged = 1;
	} else if (bundlesrc[0]) {

		info("Merging app folder into %s...", bundlebase);
		char relprefix[4600];
		snprintf(relprefix, sizeof relprefix, "usr/lib/nya/%s", name);
		if (merge_tree(c, appdir, c->rootdir, p, relprefix, total) == 0) {
			snprintf(deskbundle, sizeof deskbundle, "%s/%s", bundlebase, base);
			merged = 1;
		}
	}
	char appsdir[4400];
	snprintf(appsdir, sizeof appsdir, "%s/usr/share/applications", c->rootdir);
	make_dirs_go_brrr(appsdir, 0755);
	char linkpath[4600];
	snprintf(linkpath, sizeof linkpath, "%s/%s", appsdir, base);
	unlink(linkpath);
	char rel[4600];
	snprintf(rel, sizeof rel, "usr/share/applications/%s", base);
	if (merged) {
		if (symlink(deskbundle, linkpath) == 0) {
			if (!meow_list_has(&p->files, rel)) meow_list_add(&p->files, rel);
			info("Linked %s into the application menu", base);
		} else {
			warn("failed to link %s -> %s", linkpath, deskbundle);
		}
	} else if (copy_file(desktop, linkpath, 0644) == 0) {
		if (!meow_list_has(&p->files, rel)) meow_list_add(&p->files, rel);
		info("Installed %s into the application menu", base);
	}
	char *ddata = slurp_file(desktop, NULL);
	if (!ddata) return 0;
	char *line = ddata;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *s = trim_whiskers(line);
		if (begins_with(s, "Icon=")) {
			char *iconname = s + 5;
			trim_whiskers(iconname);
			if (*iconname) {
				if (strchr(iconname, '/') || strstr(iconname, ".png") || strstr(iconname, ".svg")) {
					char ipath[4700];
					if (iconname[0] == '/') snprintf(ipath, sizeof ipath, "%s", iconname);
					else snprintf(ipath, sizeof ipath, "%s/%s", appdir, iconname);
					while (begins_with(ipath, "./")) memmove(ipath, ipath + 2, strlen(ipath + 2) + 1);
					if (is_a_file(ipath)) host_install_icon_file(c, p, ipath, total);
					else warn("icon '%s' not found for host '%s'", iconname, name);
				} else {
					host_find_icon_name(c, p, appdir, iconname, total, 0);
				}
			}
			break;
		}
		line = nl ? nl + 1 : NULL;
	}
	free(ddata);
	return 0;
}

static void uninstall_local_host(config *c, pkg *p) {
	int i;
	for (i = 0; i < p->files.n; i++) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl > 0 && f[fl - 1] == '/') continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		unlink(rooted);
	}
	for (i = p->files.n - 1; i >= 0; i--) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl == 0 || f[fl - 1] != '/') continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		rmdir(rooted);
	}
	remove_local_pkg(c, p->name, p->version);
}

static int install_host_deps(config *c, const char *name, host_cookbook *r) {

	meow_list batch;
	memset(&batch, 0, sizeof batch);
	int i;
	for (i = 0; i < r->dependencies.n; i++) {
		const char *dep = r->dependencies.v[i];
		if (!*dep || *dep == '#') continue;
		dep_thing d;
		if (parse_dep_thing(dep, &d) != 0) continue;
		char *dname = d.name;			if (d.mod && dname) {
				char *colon = strchr(dname, ':');
			if (colon) *colon = '\0';
		}
		int in_repo = find_sync_pkg(dname) != NULL;
		free_dep_thing(&d);
		if (!in_repo) continue;
		if (find_local_pkg(dname)) continue;
		if (!meow_list_has(&batch, dep)) meow_list_add(&batch, dep);
	}
	if (batch.n > 0) {
		int j;
		for (j = 0; j < batch.n; j++) {
			info("Installing dependency %s for host %s...", batch.v[j], name);
		}
		meow_txn t;
		start_txn_thing(&t, c);
		meow_list notfound;
		memset(&notfound, 0, sizeof notfound);
		int rc = 0;
		if (plan_install(c, (const char **)batch.v, batch.n, &t, &notfound) != 0 || notfound.n > 0) {
			rc = -1;
		} else {
			int k;
			for (j = 0; j < batch.n; j++) {
				dep_thing d;
				char dname[256];
				dname[0] = '\0';
				if (parse_dep_thing(batch.v[j], &d) == 0 && d.name) {
					snprintf(dname, sizeof dname, "%s", d.name);
					free_dep_thing(&d);
				}
				for (k = 0; k < t.nadd; k++) {
					if (!t.add[k]->is_dep && t.add[k]->name && dname[0] && strcmp(t.add[k]->name, dname) == 0) {
						t.add[k]->is_dep = 1;
						t.add[k]->reason = 1;
					}
				}
			}
			int saved_ov = g_yolo_mode;
			g_yolo_mode = 1;
			if (t.nadd == 0 || send_it(c, &t, 0) != 0) rc = -1;
			g_yolo_mode = saved_ov;
		}
		meow_list_free(&notfound);
		free_txn_thing(&t);
		meow_list_free(&batch);
		if (rc != 0) {
			error("failed to install host dependencies for %s", name);
			return -1;
		}
	} else {
		meow_list_free(&batch);
	}

	for (i = 0; i < r->dependencies.n; i++) {
		const char *dep = r->dependencies.v[i];
		if (!*dep || *dep == '#') continue;
		if (find_local_pkg(dep)) continue;
		info("Installing dependency %s for host %s...", dep, name);
		meow_txn t;
		start_txn_thing(&t, c);
		meow_list notfound;
		memset(&notfound, 0, sizeof notfound);
		const char *one = dep;
		if (plan_install(c, &one, 1, &t, &notfound) != 0 || notfound.n > 0) {
			free_txn_thing(&t);
			meow_list_free(&notfound);
			error("unable to satisfy host dependency '%s' required by %s", dep, name);
			return -1;
		}
		meow_list_free(&notfound);
		if (t.nadd == 0) {
			free_txn_thing(&t);
			continue;
		}

		int k;
		for (k = 0; k < t.nadd; k++) {
			if (!t.add[k]->is_dep && t.add[k]->name && strcmp(t.add[k]->name, dep) == 0) {
				t.add[k]->is_dep = 1;
				t.add[k]->reason = 1;
			}
		}
		int saved_ov = g_yolo_mode;
		g_yolo_mode = 1;
		if (send_it(c, &t, 0) != 0) {
			g_yolo_mode = saved_ov;
			error("failed to install host dependency '%s' for %s", dep, name);
			return -1;
		}
		g_yolo_mode = saved_ov;
	}
	return 0;
}

static meow_list g_host_stack_meow;

// clone -> instructions -> staged make/cmake -> bundle or single file -> icons -> db.
static int do_host_install_inner(config *c, const char *name, host_cookbook *r) {
	char folder[512];
	if (r->folder) snprintf(folder, sizeof folder, "%s", r->folder);
	else folder_from_url(r->repo, folder, sizeof folder);
	if (!host_name_is_safe(folder)) {
		error("invalid folder name '%s' in recipe for '%s'", folder, name);
		free_host_cookbook(r);
		return -1;
	}
	const char *version = (r->version && *r->version) ? r->version : "1";

	int root = geteuid() == 0;
	const char *buser = root ? who_asked_for_this() : NULL;
	if (root && !buser) {
		error("cannot run host builds as root; run 'nya host install %s' without sudo/doas", name);
		free_host_cookbook(r);
		return -1;
	}

	if (r->dependencies.n > 0 && install_host_deps(c, name, r) != 0) {
		free_host_cookbook(r);
		return -1;
	}

	char build[4096];
	host_build_dir_thing(buser, build, sizeof build);
	if (make_dirs_go_brrr(build, 0755) != 0 && !root) {

		snprintf(build, sizeof build, "/tmp/nya-hosts-%ld", (long)geteuid());
		make_dirs_go_brrr(build, 0755);
	}
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (pw) chown(build, pw->pw_uid, pw->pw_gid);
	}

	pkg *old = find_local_pkg(name);
	if (old) {
		info("upgrading %s %s -> %s", name, old->version, version);
		uninstall_local_host(c, old);
	}

	char dir[4300];
	snprintf(dir, sizeof dir, "%s/%s", build, name);
	yeet_path(dir);
	make_dirs_go_brrr(dir, 0755);
	if (root && buser) {
		struct passwd *pw = getpwnam(buser);
		if (pw) chown(dir, pw->pw_uid, pw->pw_gid);
	}

	info("Cloning %s...", r->repo);
	char *gitav[] = { (char *)"git", (char *)"clone", (char *)"--depth", (char *)"1",
	                  r->repo, folder, NULL };
	if (run_argv_as(buser, dir, gitav) != 0) {
		error("failed to clone %s (is git installed?)", r->repo);
		free_host_cookbook(r);
		return -1;
	}
	char proj[4400];
	snprintf(proj, sizeof proj, "%s/%s", dir, folder);

	if (r->instructions.n > 0) {
		info("Running instructions for %s...", name);
		meow_list cmd;
		memset(&cmd, 0, sizeof cmd);
		meow_list_add(&cmd, "set -e");
		char cdline[600];
		snprintf(cdline, sizeof cdline, "cd '%s'", folder);
		meow_list_add(&cmd, cdline);
		int i;
		for (i = 0; i < r->instructions.n; i++) {
			char *exp = expand_sudobin(r->instructions.v[i], c->sudobin ? c->sudobin : "sudo");
			meow_list_add(&cmd, exp);
			free(exp);
		}
		long total = 1;
		for (i = 0; i < cmd.n; i++) total += strlen(cmd.v[i]) + 1;
		char *script = gimme_mem(total);
		script[0] = '\0';
		for (i = 0; i < cmd.n; i++) {
			strcat(script, cmd.v[i]);
			strcat(script, "\n");
		}
		int rc = run_sh_as(buser, dir, script, 0);
		free(script);
		meow_list_free(&cmd);
		if (rc != 0) {
			error("instructions failed for host '%s' (exit %d)", name, rc);
			free_host_cookbook(r);
			return -1;
		}
	}

	pkg *p = new_meowpkg("local");
	p->name = dupe_string(name);
	p->version = dupe_string(version);
	if (r->desc && *r->desc) p->desc = dupe_string(r->desc);
	p->url = dupe_string(r->repo);
	p->reason = 0;
	p->validation = dupe_string("none");
	p->is_local = 1;
	long long total_size = 0;

	char stage[4400];
	snprintf(stage, sizeof stage, "%s/%s.stage", dir, name);
	yeet_path(stage);
	make_dirs_go_brrr(stage, 0755);
	char bundlesrc[4700] = "";

	int rc2 = -1;
	if (host_try_staged(dir, proj, folder, stage, buser)) {
		info("Installing %s (project install rules)...", name);
		if (merge_tree(c, stage, c->rootdir, p, "", &total_size) == 0) rc2 = 0;
		else error("failed to merge staged install for '%s'", name);
	} else {
		char entry[4600] = "";
		int have_entry = 0;
		if (r->binary) {
			snprintf(entry, sizeof entry, "%s", r->binary);
			while (begins_with(entry, "./")) memmove(entry, entry + 2, strlen(entry + 2) + 1);
			have_entry = 1;
		} else if (host_detect_entry(proj, name, folder, entry, sizeof entry) == 0) {
			have_entry = 1;
		}
		if (!have_entry) {
			error("no [binary] in recipe and none could be detected for host '%s'", name);
			free_meowpkg(p);
			free_host_cookbook(r);
			yeet_path(stage);
			return -1;
		}
		char epath[4700];
		snprintf(epath, sizeof epath, "%s/%s", proj, entry);
		if (is_a_folder(epath)) {
			char sub[4600] = "";
			if (host_detect_entry(epath, name, folder, sub, sizeof sub) != 0) {
				free_meowpkg(p);
				free_host_cookbook(r);
				yeet_path(stage);
				return -1;
			}
			char tmp2[4700];
			snprintf(tmp2, sizeof tmp2, "%s/%s", epath, sub);
			snprintf(epath, sizeof epath, "%s", tmp2);
		}
		struct stat est;
		if (stat(epath, &est) != 0 || !S_ISREG(est.st_mode) || !(est.st_mode & 0111)) {
			error("binary '%s' for host '%s' not found or not executable (did the instructions produce it?)",
			      entry, name);
			free_meowpkg(p);
			free_host_cookbook(r);
			yeet_path(stage);
			return -1;
		}
		char *slash = strrchr(epath, '/');
		char entrydir[4700];
		snprintf(entrydir, sizeof entrydir, "%.*s", (int)(slash - epath), epath);
		const char *entrybase = slash + 1;
		snprintf(bundlesrc, sizeof bundlesrc, "%s", entrydir);
		if (has_runtime_artifacts(entrydir, entrybase)) {
			char relprefix[4600];
			snprintf(relprefix, sizeof relprefix, "usr/lib/nya/%s", name);
			info("Installing %s (bundle: %s)...", name, entrydir);
			if (merge_tree(c, entrydir, c->rootdir, p, relprefix, &total_size) != 0) {
				error("failed to install bundle for '%s'", name);
				free_meowpkg(p);
				free_host_cookbook(r);
				yeet_path(stage);
				return -1;
			}
			char rp[4600];
			snprintf(rp, sizeof rp, "%s/", relprefix);
			meow_list_add(&p->files, rp);
			char bindir[4300];
			snprintf(bindir, sizeof bindir, "%s/usr/bin", c->rootdir);
			make_dirs_go_brrr(bindir, 0755);
			char linkpath[4400];
			snprintf(linkpath, sizeof linkpath, "%s/%s", bindir, name);
			unlink(linkpath);
			char target[512];
			snprintf(target, sizeof target, "../lib/nya/%s/%s", name, entrybase);
			if (symlink(target, linkpath) != 0) {
				error("failed to create symlink %s", linkpath);
				free_meowpkg(p);
				free_host_cookbook(r);
				yeet_path(stage);
				return -1;
			}
			char lrel[512];
			snprintf(lrel, sizeof lrel, "usr/bin/%s", name);
			meow_list_add(&p->files, lrel);
		} else {
			char bindir[4300];
			snprintf(bindir, sizeof bindir, "%s/usr/bin", c->rootdir);
			make_dirs_go_brrr(bindir, 0755);
			char dst[4400];
			snprintf(dst, sizeof dst, "%s/%s", bindir, name);
			info("Installing %s...", name);
			if (copy_file(epath, dst, est.st_mode & 07777) != 0) {
				error("failed to install %s", dst);
				free_meowpkg(p);
				free_host_cookbook(r);
				yeet_path(stage);
				return -1;
			}
			char lrel[512];
			snprintf(lrel, sizeof lrel, "usr/bin/%s", name);
			meow_list_add(&p->files, lrel);
			total_size += est.st_size;
		}
		rc2 = 0;
	}
	yeet_path(stage);
	if (rc2 != 0) {
		free_meowpkg(p);
		free_host_cookbook(r);
		return -1;
	}
	if (p->files.n == 0) {
		error("nothing was installed for host '%s'", name);
		free_meowpkg(p);
		free_host_cookbook(r);
		return -1;
	}
	host_auto_logos(c, p, proj, name, folder, &total_size);
	if (r->app && *r->app) {
		host_app_menu(c, p, proj, name, r->app, bundlesrc, &total_size);
	}
	p->isize = total_size;
	if (write_local_pkg(c, p) != 0) {
		error("failed to register '%s' in the local database", name);
		free_meowpkg(p);
		free_host_cookbook(r);
		return -1;
	}
	{
		char mdir[4096], mpath[4600];
		snprintf(mdir, sizeof mdir, "%s/local/%s-%s", c->dbpath, p->name, p->version);
		snprintf(mpath, sizeof mpath, "%s/nya-host", mdir);
		int mfd = open(mpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (mfd >= 0) {
			if (r->fp[0]) (void)write(mfd, r->fp, strlen(r->fp));
			close(mfd);
		}
	}
	msg("%s installed (from %s)", name, r->repo);
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	g_n_installed = 0;
	free(g_repo_pkgs);
	g_repo_pkgs = NULL;
	g_n_repo_pkgs = 0;
	load_everything(c);
	free_meowpkg(p);
	free_host_cookbook(r);
	return 0;
}



static int do_host_install(config *c, const char *name, host_cookbook *r) {
	int i;
	for (i = 0; i < g_host_stack_meow.n; i++) {
		if (strcmp(g_host_stack_meow.v[i], name) == 0) {
			error("circular host dependency detected involving '%s'", name);
			free_host_cookbook(r);
			return -1;
		}
	}
	meow_list_add(&g_host_stack_meow, name);
	int rc = do_host_install_inner(c, name, r);
	for (i = g_host_stack_meow.n - 1; i >= 0; i--) {
		if (strcmp(g_host_stack_meow.v[i], name) == 0) {
			free(g_host_stack_meow.v[i]);
			g_host_stack_meow.v[i] = g_host_stack_meow.v[g_host_stack_meow.n - 1];
			g_host_stack_meow.n--;
			break;
		}
	}
	return rc;
}

int install_host_thing(config *c, const char *name) {
	if (!host_name_is_safe(name)) {
		error("invalid host name '%s'", name);
		return -1;
	}
	host_cookbook r;
	memset(&r, 0, sizeof r);
	if (fetch_host_cookbook(c, name, &r, 0) != 0) return -1;
	if (!r.repo) {
		error("recipe for host '%s' has no [repo] url", name);
		free_host_cookbook(&r);
		return -1;
	}
	return do_host_install(c, name, &r);
}

int try_install_host(config *c, const char *name) {
	if (!host_name_is_safe(name)) return -1;
	host_cookbook r;
	memset(&r, 0, sizeof r);
	if (fetch_host_cookbook(c, name, &r, 1) != 0) {
		warn("%s: not found in nya-hosts", name);
		return -1;
	}
	if (!r.repo) {
		warn("%s: not found in nya-hosts", name);
		free_host_cookbook(&r);
		return -1;
	}
	return do_host_install(c, name, &r);
}

int update_hosts(config *c, const char **names, int n) {
	if (!c->hostsrepo || !*c->hostsrepo) return 0;
	meow_list hosts;
	memset(&hosts, 0, sizeof hosts);
	int i;
	if (n > 0) {
		for (i = 0; i < n; i++) meow_list_add(&hosts, names[i]);
	} else {
		for (i = 0; i < g_n_installed; i++) {
			pkg *l = g_installed_pkgs[i];
			if (!l->name || !l->is_host) continue;
			meow_list_add(&hosts, l->name);
		}
	}
	if (hosts.n == 0) {
		meow_list_free(&hosts);
		return 0;
	}
	info("checking for nya-hosts updates for %d host package(s)", hosts.n);
	int updated = 0;
	int checked = 0;
	for (i = 0; i < hosts.n; i++) {
		const char *name = hosts.v[i];
		pkg *l = find_local_pkg(name);
		if (!l) continue;
		host_cookbook r;
		memset(&r, 0, sizeof r);
		if (fetch_host_cookbook(c, name, &r, 1) != 0) {
			warn("%s: failed to fetch current recipe", name);
			continue;
		}
		if (!r.repo) {
			free_host_cookbook(&r);
			continue;
		}
		checked++;
		char stored[65] = "";
		char mpath[4600];
		snprintf(mpath, sizeof mpath, "%s/local/%s-%s/nya-host", c->dbpath, name, l->version ? l->version : "1");
		char *s = slurp_file(mpath, NULL);
		if (s) {
			size_t sl = strlen(s);
			while (sl > 0 && (s[sl - 1] == '\n' || s[sl - 1] == '\r')) s[--sl] = '\0';
			snprintf(stored, sizeof stored, "%s", s);
			free(s);
		}
		if (stored[0] && strcmp(stored, r.fp) == 0) {
			free_host_cookbook(&r);
			continue;
		}
		info("upgrading host %s (recipe changed)", name);
		if (do_host_install(c, name, &r) == 0) updated++;
	}
	meow_list_free(&hosts);
	if (updated == 0 && checked > 0) msg("no host updates available");
	return 0;
}

static void host_repo_slug_thing(const char *url, char *out, size_t n) {
	const char *p = url;
	if (strncmp(p, "https://", 8) == 0) p += 8;
	else if (strncmp(p, "http://", 7) == 0) p += 7;
	size_t i, o = 0;
	for (i = 0; p[i] && o < n - 1; i++) {
		unsigned char ch = (unsigned char)p[i];
		if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') out[o++] = (char)ch;
		else if (o > 0 && out[o - 1] != '-') out[o++] = '-';
	}
	while (o > 0 && out[o - 1] == '-') o--;
	out[o] = '\0';
	if (o == 0) snprintf(out, n, "hosts");
}

static int host_term_matches(const char *name, const char *desc, const char *term) {
	if (strcasestr(name, term) || (desc && strcasestr(desc, term))) return 1;
	char *copy = dupe_string(name);
	char *save = NULL;
	int hit = 0;
	for (char *tok = strtok_r(copy, " -_.", &save); tok; tok = strtok_r(NULL, " -_.", &save)) {
		if (strcasestr(tok, term)) {
			hit = 1;
			break;
		}
	}
	free(copy);
	return hit;
}

static int host_term_matches(const char *name, const char *desc, const char *term);
static int search_host_index(config *c, host_index_thing *e, int n, const char **terms, int nt) {
	int hits = 0;
	int i;
	for (i = 0; i < n; i++) {
		if (!e[i].name || !*e[i].name) continue;
		if (find_sync_pkg(e[i].name)) continue;
		int matched = 1;
		int j;
		for (j = 0; j < nt; j++) {
			if (host_term_matches(e[i].name, e[i].desc, terms[j])) continue;
			matched = 0;
			break;
		}
		if (!matched) continue;
		const char *ver = (e[i].version && *e[i].version) ? e[i].version : "1";
		int installed = find_local_pkg(e[i].name) != NULL;
		printf("%shosts/%s %s%s%s%s%s\n", col_yellow(), e[i].name, col_reset(), col_bold(), ver, col_reset(),
		       installed ? " [installed]" : "");
		if (e[i].desc && *e[i].desc) printf("    %s\n", e[i].desc);
		hits++;
	}
	return hits;
}

static void github_pages_to_git(const char *url, char *out, size_t n) {



	const char *p = url;
	const char *scheme = NULL;
	if (strncmp(p, "https://", 8) == 0) {
		scheme = "https://";
		p += 8;
	} else if (strncmp(p, "http://", 7) == 0) {
		scheme = "http://";
		p += 7;
	}
	const char *dot = strstr(p, ".github.io");
	if (scheme && dot && dot > p) {
		size_t userlen = (size_t)(dot - p);
		const char *rest = dot + 10;
		const char *slash = strchr(rest, '/');
		if (slash && slash[1]) {
			const char *repo = slash + 1;
			size_t repolen = strlen(repo);
			while (repolen > 0 && repo[repolen - 1] == '/') repolen--;
			if (repolen > 0) {
				snprintf(out, n, "https://github.com/%.*s/%.*s.git",
				         (int)userlen, p, (int)repolen, repo);
				return;
			}
		}
	}
	snprintf(out, n, "%s", url);
}

static int search_hosts_in_dir(config *c, const char *root, const char **terms, int n) {
	(void)c;
	int hits = 0;
	DIR *d = opendir(root);
	if (!d) return 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char path[4600];
		snprintf(path, sizeof path, "%s/%s", root, de->d_name);
		struct stat st;
		if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		char *data = slurp_file(path, NULL);
		if (!data) continue;
		host_cookbook r;
		memset(&r, 0, sizeof r);
		if (parse_host_cookbook(data, &r) != 0) {
			free(data);
			continue;
		}
		free(data);
		const char *name = de->d_name;
		if (find_sync_pkg(name)) {
			free_host_cookbook(&r);
			continue;
		}
		int matched = 1;
		int j;
		for (j = 0; j < n; j++) {
			if (host_term_matches(name, r.desc, terms[j])) continue;
			matched = 0;
			break;
		}
		if (!matched) {
			free_host_cookbook(&r);
			continue;
		}
		const char *ver = (r.version && *r.version) ? r.version : "1";
		int installed = find_local_pkg(name) != NULL;
		printf("%shosts/%s %s%s%s%s%s\n", col_yellow(), name, col_reset(), col_bold(), ver, col_reset(),
		       installed ? " [installed]" : "");
		if (r.desc && *r.desc) printf("    %s\n", r.desc);
		free_host_cookbook(&r);
		hits++;
	}
	closedir(d);
	return hits;
}

int search_hosts(config *c, const char **terms, int n) {
	if (n <= 0 || !c->hostsrepo || !*c->hostsrepo) return 0;
	int hits = 0;
	host_index_thing *idx = NULL;
	int nidx = 0;
	if (load_host_index(c, &idx, &nidx) == 0) {
		hits = search_host_index(c, idx, nidx, terms, n);
		free_host_entries(idx, nidx);
	} else if (is_a_folder(c->hostsrepo)) {
		hits = search_hosts_in_dir(c, c->hostsrepo, terms, n);
	} else {
		const char *user = geteuid() == 0 ? who_asked_for_this() : NULL;
		const char *home = NULL;
		if (user) {
			struct passwd *pw = getpwnam(user);
			if (pw && pw->pw_dir && *pw->pw_dir) home = pw->pw_dir;
		}
		if (!home) home = getenv("HOME");
		char slug[256];
		host_repo_slug_thing(c->hostsrepo, slug, sizeof slug);
		char cache[4400];
		if (home && *home) snprintf(cache, sizeof cache, "%s/.cache/nya/hosts-search", home);
		else snprintf(cache, sizeof cache, "/tmp/nya-hosts-search-%ld", (long)geteuid());
		char root[4600];
		snprintf(root, sizeof root, "%s/%s", cache, slug);
		int refresh = 1;
		struct stat st;
		if (is_a_folder(root) && stat(root, &st) == 0 &&
		    (long long)time(NULL) - (long long)st.st_mtime < 3600) {
			refresh = 0;
		}
		if (refresh) {
			yeet_path(root);
			if (make_dirs_go_brrr(cache, 0755) != 0) {
				if (user) {
					snprintf(cache, sizeof cache, "/tmp/nya-hosts-search-%ld", (long)geteuid());
					snprintf(root, sizeof root, "%s/%s", cache, slug);
				}
				if (make_dirs_go_brrr(cache, 0755) != 0) return 0;
			}
			if (user) {
				struct passwd *pw = getpwnam(user);
				if (pw) chown(cache, pw->pw_uid, pw->pw_gid);
			}
					char giturl[4600];
			github_pages_to_git(c->hostsrepo, giturl, sizeof giturl);
			char *gitav[] = { (char *)"git", (char *)"clone", (char *)"--depth", (char *)"1",
			                  (char *)giturl, (char *)root, NULL };
			if (run_argv_as(user, NULL, gitav) != 0) {
				warn("failed to fetch nya-hosts index (%s)", giturl);
				return 0;
			}
		}
		hits = search_hosts_in_dir(c, root, terms, n);
	}
	if (hits == 0) msg("no hosts found matching the search terms");
	return hits;
}
