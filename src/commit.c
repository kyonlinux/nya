// commit.c — the part that actually touches your filesystem. scary. careful.
// lock, extract, scriptlets, .pacnew/.pacsave, hooks, and the local database.

#include "nya.h"

static void yeet_cached_tarballs(config *c, pkg *p);

static int lock_fd = -1;
static char lock_path[4096];

// same db.lck as pacman. one transaction at a time, or chaos.
static int lock_the_db(config *c) {
	char p[4096];
	snprintf(p, sizeof p, "%s/db.lck", c->dbpath);
	snprintf(lock_path, sizeof lock_path, "%s", p);
	make_dirs_go_brrr(c->dbpath, 0755);
	lock_fd = open(p, O_CREAT | O_RDWR, 0644);
	if (lock_fd < 0) {
		error("could not lock database: %s", strerror(errno));
		lock_path[0] = '\0';
		return -1;
	}
	if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
		error("failed to init transaction (unable to lock database)");
		error("if you're sure a package manager is not already running, you can remove %s", p);
		close(lock_fd);
		lock_fd = -1;
		lock_path[0] = '\0';
		return -1;
	}
	return 0;
}

static void unlock_the_db(void) {
	if (lock_fd >= 0) {
		flock(lock_fd, LOCK_UN);
		close(lock_fd);
		lock_fd = -1;
		if (lock_path[0]) {
			unlink(lock_path);
			lock_path[0] = '\0';
		}
	}
}

// single-quote everything. the shell is a feral gremlin and must be contained.
static char *quote_for_shell(const char *s) {
	if (!s) return dupe_string("");
	size_t n = strlen(s);
	char *out = gimme_mem(n * 4 + 4);
	char *p = out;
	*p++ = '\'';
	while (*s) {
		if (*s == '\'') {
			memcpy(p, "'\\''", 4);
			p += 4;
		} else {
			*p++ = *s;
		}
		s++;
	}
	*p++ = '\'';
	*p = '\0';
	return out;
}

static int run_pkg_scriptlet(config *c, const char *data, long len, const char *func, const char *a1, const char *a2) {
	char scr[] = "/tmp/nya-scr-XXXXXX";
	int fd = mkstemp(scr);
	if (fd < 0) return -1;
	long off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(scr);
			return -1;
		}
		off += w;
	}
	close(fd);
	char wrap[] = "/tmp/nya-wrap-XXXXXX";
	int wfd = mkstemp(wrap);
	if (wfd < 0) {
		unlink(scr);
		return -1;
	}
	char *q1 = quote_for_shell(a1);
	char *q2 = quote_for_shell(a2);
	char *qs = quote_for_shell(scr);
	char buf[8192];
	if (a2) snprintf(buf, sizeof buf, "#!/bin/sh\numask 022\n. %s\nif command -v %s >/dev/null 2>&1; then %s %s %s; fi\n", qs, func, func, q1, q2);
	else if (a1) snprintf(buf, sizeof buf, "#!/bin/sh\numask 022\n. %s\nif command -v %s >/dev/null 2>&1; then %s %s; fi\n", qs, func, func, q1);
	else snprintf(buf, sizeof buf, "#!/bin/sh\numask 022\n. %s\nif command -v %s >/dev/null 2>&1; then %s; fi\n", qs, func, func);
	write(wfd, buf, strlen(buf));
	close(wfd);
	chmod(wrap, 0755);
	free(q1);
	free(q2);
	free(qs);
	pid_t pid = fork();
	if (pid < 0) {
		unlink(scr);
		unlink(wrap);
		return -1;
	}
	if (pid == 0) {
		chdir(c->rootdir);
		char home[4096];
		snprintf(home, sizeof home, "%s/root", c->rootdir);
		setenv("HOME", home, 1);
		execl("/bin/sh", "sh", wrap, (char *)NULL);
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) break;
	}
	unlink(scr);
	unlink(wrap);
	if (WIFEXITED(st) && WEXITSTATUS(st) != 0) {
		warn("scriptlet '%s' failed with exit status %d", func, WEXITSTATUS(st));
		return -1;
	}
	return 0;
}

static void apply_file_metadata(const char *path, tar_thing *e, int owner) {
	if (owner) {
		chown(path, e->uid, e->gid);
	}
	chmod(path, e->mode & 07777);
	struct timespec ts[2];
	ts[0].tv_sec = e->mtime;
	ts[0].tv_nsec = 0;
	ts[1].tv_sec = e->mtime;
	ts[1].tv_nsec = 0;
	utimensat(AT_FDCWD, path, ts, 0);
}

static int is_noupgrade_file(config *c, const char *relpath) {
	int i;
	for (i = 0; i < c->noupgrade.n; i++) {
		if (fnmatch(c->noupgrade.v[i], relpath, 0) == 0) return 1;
	}
	return 0;
}

static int spit_file_from_tar(tar_walker *t, tar_thing *e, const char *dest, char *shaout) {
	int want_sha = shaout != NULL;
	char tmpl[4300];
	int fd = temp_file_next_to(dest, tmpl, sizeof tmpl);
	if (fd < 0) {
		error("could not create temp file for %s: %s", dest, strerror(errno));
		return -1;
	}
	fchmod(fd, e->mode & 0777);
	hashy_ctx ctx;
	int have_ctx = 0;
	char buf[65536];
	long long remain = e->size;
	while (remain > 0) {
		long n = remain > (long long)sizeof buf ? (long long)sizeof buf : remain;
		long got = tar_read(t, buf, n);
		if (got <= 0) break;
		if (want_sha) {
			if (!have_ctx) {
				hashy_start(&ctx);
				have_ctx = 1;
			}
			hashy_feed(&ctx, buf, got);
		}
		long off = 0;
		while (off < got) {
			ssize_t w = write(fd, buf + off, got - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				close(fd);
				unlink(tmpl);
				return -1;
			}
			off += w;
		}
		remain -= got;
	}
	if (close(fd) != 0) {
		unlink(tmpl);
		return -1;
	}
	if (rename(tmpl, dest) != 0) {
		error("could not install %s: %s", dest, strerror(errno));
		unlink(tmpl);
		return -1;
	}
	if (want_sha) {
		if (!have_ctx) hashy_start(&ctx);
		hashy_finish(&ctx, shaout);
	}
	return 0;
}

// unpack the tarball. directories first-ish, modes last, atomic files always.
static int extract_meowpkg(config *c, pkg *p, const char *label) {
	meow_reader *r = open_any_reader(p->filename);
	if (!r) {
		error("could not open package file %s", p->filename);
		return -1;
	}
	meow_list_free(&p->files);
	memset(&p->files, 0, sizeof p->files);
	meow_list dirs;
	memset(&dirs, 0, sizeof dirs);
	meow_list dirmodes;
	memset(&dirmodes, 0, sizeof dirmodes);
	tar_walker t;
	tar_init(&t, r);
	tar_thing e;
	int owner = geteuid() == 0;
	int rc = 0;
	int tty = isatty(fileno(stderr));
	int bar = tty && p->nfiles > 0;
	int done = 0;
	if (bar) {
		draw_progress_bar(label, 0, p->nfiles);
	} else {
		msg("%s", label);
	}
	while (tar_next(&t, &e) > 0) {
		char clean[4096];
		if (tar_safe_path(e.name, clean, sizeof clean) != 0) {
			warn("skipping unsafe path '%s'", e.name);
			tar_skip(&t);
			continue;
		}
		if (strchr(clean, '/') == NULL && clean[0] == '.') {
			tar_skip(&t);
			continue;
		}
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, clean);
		if (e.type == '5') {
			if (make_dirs_go_brrr(rooted, e.mode & 07777) != 0 && !is_a_folder(rooted)) {
				error("could not create directory %s", rooted);
				rc = -1;
			}
			size_t cl = strlen(clean);
			char *ws = gimme_mem(cl + 2);
			sprintf(ws, "%s%s", clean, (cl > 0 && clean[cl - 1] == '/') ? "" : "/");
			meow_list_add_own(&p->files, ws);
			meow_list_add(&dirs, rooted);
			char mbuf[32];
			snprintf(mbuf, sizeof mbuf, "%lld", e.mode);
			meow_list_add(&dirmodes, mbuf);
			tar_skip(&t);
			if (bar) draw_progress_bar(label, ++done, p->nfiles);
		} else if (e.type == '0') {
			int is_backup = meow_list_has(&p->backup, clean);
			int is_noup = is_noupgrade_file(c, clean);
			int exists = lstat(rooted, &(struct stat){0}) == 0;
			char sha_in[65];
			char *sha_arg = is_backup ? sha_in : NULL;
			if (is_backup && exists) {
				char tmpl[4300];
				snprintf(tmpl, sizeof tmpl, "%s/.nya-tmp-XXXXXX", c->rootdir);
				char *slash = strrchr(rooted, '/');
				if (slash) {
					snprintf(tmpl, sizeof tmpl, "%.*s/.nya-tmp-XXXXXX", (int)(slash - rooted), rooted);
				}
				int tfd = mkstemp(tmpl);
				if (tfd < 0) {
					error("could not create temp file for %s", rooted);
					rc = -1;
					tar_skip(&t);
					continue;
				}
				close(tfd);
				if (spit_file_from_tar(&t, &e, tmpl, sha_arg) != 0) {
					unlink(tmpl);
					rc = -1;
					continue;
				}
				char sha_ex[65];
				if (hashy_file(rooted, sha_ex) == 0 && strcmp(sha_ex, sha_in) == 0) {
					rename(tmpl, rooted);
					apply_file_metadata(rooted, &e, owner);
				} else {
					char pacnew[4400];
					snprintf(pacnew, sizeof pacnew, "%s.pacnew", rooted);
					rename(tmpl, pacnew);
					apply_file_metadata(pacnew, &e, owner);
					warn("%s installed as %s.pacnew", rooted, rooted);
				}
			} else if (is_noup && exists) {
				char pacnew[4400];
				snprintf(pacnew, sizeof pacnew, "%s.pacnew", rooted);
				if (spit_file_from_tar(&t, &e, pacnew, sha_in) != 0) {
					rc = -1;
					continue;
				}
				apply_file_metadata(pacnew, &e, owner);
				warn("%s installed as %s.pacnew", rooted, rooted);
			} else {
				if (spit_file_from_tar(&t, &e, rooted, sha_arg) != 0) {
					rc = -1;
					continue;
				}
				apply_file_metadata(rooted, &e, owner);
			}
			meow_list_add(&p->files, clean);
			if (bar) draw_progress_bar(label, ++done, p->nfiles);
		} else if (e.type == '2') {
			unlink(rooted);
			if (symlink(e.linkname, rooted) != 0) {
				warn("could not create symlink %s -> %s", rooted, e.linkname);
			}
			if (owner) lchown(rooted, e.uid, e.gid);
			meow_list_add(&p->files, clean);
			tar_skip(&t);
			if (bar) draw_progress_bar(label, ++done, p->nfiles);
		} else if (e.type == '1') {
			char target[4096];
			if (tar_safe_path(e.linkname, target, sizeof target) == 0) {
				char rooted_t[4300];
				snprintf(rooted_t, sizeof rooted_t, "%s/%s", c->rootdir, target);
				unlink(rooted);
				if (link(rooted_t, rooted) != 0) {
					warn("could not create hardlink %s -> %s", rooted, rooted_t);
				}
			} else {
				warn("skipping unsafe hardlink '%s'", e.linkname);
			}
			meow_list_add(&p->files, clean);
			tar_skip(&t);
			if (bar) draw_progress_bar(label, ++done, p->nfiles);
		} else if (e.type == '6') {
			unlink(rooted);
			mkfifo(rooted, e.mode & 07777);
			apply_file_metadata(rooted, &e, owner);
			meow_list_add(&p->files, clean);
			tar_skip(&t);
			if (bar) draw_progress_bar(label, ++done, p->nfiles);
		} else {
			tar_skip(&t);
		}
	}
	int i;
	for (i = dirs.n - 1; i >= 0; i--) {
		long long mode = atoll(dirmodes.v[i]);
		chmod(dirs.v[i], mode & 07777);
	}
	meow_list_free(&dirs);
	meow_list_free(&dirmodes);
	close_reader(r);
	if (bar) finish_progress_bar();
	return rc;
}

static void yeet_old_files(config *c, pkg *p, const pkg *newp, int keep_backup) {
	int i;
	for (i = 0; i < p->files.n; i++) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl > 0 && f[fl - 1] == '/') continue;
		if (keep_backup && meow_list_has(&p->backup, f)) continue;
		if (is_noupgrade_file(c, f)) continue;
		if (file_has_other_owner(f, p->name)) continue;
		if (newp && meow_list_has(&newp->files, f)) continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		struct stat st;
		if (lstat(rooted, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) continue;
		unlink(rooted);
	}
	for (i = p->files.n - 1; i >= 0; i--) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl == 0 || f[fl - 1] != '/') continue;
		if (file_has_other_owner(f, p->name)) continue;
		if (newp && meow_list_has(&newp->files, f)) continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		rmdir(rooted);
	}
}

static int yeet_pkg(config *c, pkg *p, int nosave) {
	if (!p->files_loaded) load_local_pkg_files(c, p);
	if (p->install_data && p->install_len > 0) {
		run_pkg_scriptlet(c, p->install_data, p->install_len, "pre_remove", NULL, NULL);
	}
	meow_map *sha = NULL;
	if (p->mtree_data && p->mtree_len > 0) {
		sha = hashy_mtree_map(p->mtree_data, p->mtree_len);
	}
	int i;
	for (i = 0; i < p->files.n; i++) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl > 0 && f[fl - 1] == '/') continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		struct stat st;
		if (lstat(rooted, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) continue;
		if (file_has_other_owner(f, p->name)) continue;
		int is_backup = meow_list_has(&p->backup, f);
		if (is_backup && !nosave && S_ISREG(st.st_mode)) {
			char hex[65];
			if (hashy_file(rooted, hex) == 0) {
				const char *orig = sha ? meow_map_get(sha, f) : NULL;
				if (!orig || strcasecmp(orig, hex) != 0) {
					char pacsave[4400];
					snprintf(pacsave, sizeof pacsave, "%s.pacsave", rooted);
					if (rename(rooted, pacsave) == 0) {
						warn("%s saved as %s", rooted, pacsave);
						continue;
					}
				}
			}
		}
		unlink(rooted);
	}
	for (i = p->files.n - 1; i >= 0; i--) {
		const char *f = p->files.v[i];
		size_t fl = strlen(f);
		if (fl == 0 || f[fl - 1] != '/') continue;
		if (file_has_other_owner(f, p->name)) continue;
		char rooted[4300];
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
		rmdir(rooted);
	}
	if (p->install_data && p->install_len > 0) {
		run_pkg_scriptlet(c, p->install_data, p->install_len, "post_remove", NULL, NULL);
	}
	remove_local_pkg(c, p->name, p->version);
	log_thing("removed %s (%s)", p->name, p->version);
	yeet_cached_tarballs(c, p);
	if (sha) meow_map_free(sha);
	return 0;
}

static void yeet_cached_tarballs(config *c, pkg *p) {
	if (!p->name) return;
	int i;
	for (i = 0; i < c->cachedirs.n; i++) {
		const char *dir = rooted_path(c, c->cachedirs.v[i]);
		if (p->filename && *p->filename) {
			char path[4600];
			snprintf(path, sizeof path, "%s/%s", dir, p->filename);
			if (is_a_file(path)) {
				unlink(path);
				log_thing("removed cached file %s", p->filename);
			}
		}
		char prefix[512];
		snprintf(prefix, sizeof prefix, "%s-", p->name);
		size_t plen = strlen(prefix);
		DIR *d = opendir(dir);
		if (!d) continue;
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			const char *n = de->d_name;
			if (strncmp(n, prefix, plen) != 0) continue;
			if (!isdigit((unsigned char)n[plen])) continue;
			if (!strstr(n, ".pkg.tar.")) continue;
			char path[4600];
			snprintf(path, sizeof path, "%s/%s", dir, n);
			if (is_a_file(path)) {
				unlink(path);
				log_thing("removed cached file %s", n);
			}
		}
		closedir(d);
	}
}

static int is_in_rm_list(meow_txn *t, const char *name) {
	int i;
	for (i = 0; i < t->nrm; i++) {
		if (t->rm[i]->name && strcmp(t->rm[i]->name, name) == 0) return 1;
	}
	return 0;
}

static int install_meowpkg(config *c, pkg *p, meow_txn *t, const char *label) {
	pkg *old = find_local_pkg(p->name);
	if (old && is_in_rm_list(t, old->name)) old = NULL;
	if (p->is_upgrade && old) {
		if (p->install_data && p->install_len > 0) {
			run_pkg_scriptlet(c, p->install_data, p->install_len, "pre_upgrade", p->version, old->version);
		}
		yeet_old_files(c, old, p, 1);
	} else {
		if (p->install_data && p->install_len > 0) {
			run_pkg_scriptlet(c, p->install_data, p->install_len, "pre_install", p->version, NULL);
		}
	}
	if (extract_meowpkg(c, p, label) != 0) return -1;
	if (p->is_upgrade && old) {
		if (p->install_data && p->install_len > 0) {
			run_pkg_scriptlet(c, p->install_data, p->install_len, "post_upgrade", p->version, old->version);
		}
	} else {
		if (p->install_data && p->install_len > 0) {
			run_pkg_scriptlet(c, p->install_data, p->install_len, "post_install", p->version, NULL);
		}
	}
	free(p->validation);
	p->validation = dupe_string((p->sha256sum && *p->sha256sum) ? "sha256" : "none");
	if (write_local_pkg(c, p) != 0) return -1;
	if (p->is_upgrade && old) {
		if (strcmp(old->version, p->version) != 0) {
			remove_local_pkg(c, old->name, old->version);
		}
		log_thing("upgraded %s (%s -> %s)", p->name, old->version, p->version);
	} else {
		log_thing("installed %s (%s)", p->name, p->version);
	}
	return 0;
}

static int is_cached_file_ok(pkg *p, const char *path) {
	if (p->csize > 0) {
		struct stat st;
		if (stat(path, &st) != 0) return 0;
		if (st.st_size != p->csize) {
			warn("cached file %s has wrong size, re-fetching", path);
			return 0;
		}
		return 1;
	}
	return verify_pkg_file(NULL, p, path) == 0;
}

int download_txn_things(config *c, meow_txn *t) {
	if (t->nadd == 0) return 0;
	if (c->cachedirs.n > 0) make_dirs_go_brrr(c->cachedirs.v[0], 0755);
	download_job *jobs = gimme_zeroed_mem(t->nadd, sizeof *jobs);
	pkg **need = gimme_zeroed_mem(t->nadd, sizeof *need);
	char **tmps = gimme_zeroed_mem(t->nadd, sizeof *tmps);
	int n = 0;
	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (!p->filename || p->filename[0] == '/' || begins_with(p->filename, "./")) continue;
		if (!p->repo) continue;
		char cached[4096];
		if (find_in_cache(c, p->filename, cached, sizeof cached) == 0) {
			if (is_cached_file_ok(p, cached)) {
				free(p->filename);
				p->filename = dupe_string(cached);
				continue;
			}
		}
		repo *r = find_repo(c, p->repo);
		if (!r || r->servers.n == 0) {
			error("no servers configured for repository '%s'", p->repo);
			for (i = 0; i < n; i++) {
				free(tmps[i]);
				int j;
				for (j = 0; j < jobs[i].nurls; j++) free(jobs[i].urls[j]);
				free(jobs[i].urls);
			}
			free(jobs);
			free(need);
			free(tmps);
			return -1;
		}
		char tmp[4200];
		snprintf(tmp, sizeof tmp, "%s/.nya-%s-%ld", c->cachedirs.v[0], p->filename, (long)getpid());
		jobs[n].dest = dupe_string(tmp);
		jobs[n].urls = gimme_zeroed_mem(r->servers.n, sizeof(char *));
		int j;
		for (j = 0; j < r->servers.n; j++) {
			size_t sl = strlen(r->servers.v[j]);
			int need_slash = sl > 0 && r->servers.v[j][sl - 1] != '/';
			char *u = gimme_mem(sl + need_slash + strlen(p->filename) + 1);
			sprintf(u, "%s%s%s", r->servers.v[j], need_slash ? "/" : "", p->filename);
			jobs[n].urls[j] = u;
			jobs[n].nurls++;
		}
		tmps[n] = dupe_string(tmp);
		need[n] = p;
		n++;
	}
	if (n > 0) {
		if (g_yapping) msg("downloading %d package(s)", n);
		download_many(c, jobs, n);
	}
	int rc = 0;
	for (i = 0; i < n; i++) {
		if (jobs[i].ok) {
			if (verify_pkg_file(c, need[i], tmps[i]) != 0) {
				unlink(tmps[i]);
				error("failed to retrieve some files");
				rc = -1;
				continue;
			}
			char final[4200];
			snprintf(final, sizeof final, "%s/%s", c->cachedirs.v[0], need[i]->filename);
			make_dirs_go_brrr(c->cachedirs.v[0], 0755);
			rename(tmps[i], final);
			free(need[i]->filename);
			need[i]->filename = dupe_string(final);
		} else {
			unlink(tmps[i]);
			if (jobs[i].err[0]) error("%s", jobs[i].err);
			rc = -1;
		}
	}
	for (i = 0; i < n; i++) {
		free(tmps[i]);
		int j;
		for (j = 0; j < jobs[i].nurls; j++) free(jobs[i].urls[j]);
		free(jobs[i].urls);
		free((char *)jobs[i].dest);
		free(jobs[i].data);
	}
	free(jobs);
	free(need);
	free(tmps);
	return rc;
}

// fetch can pull in already-local archives (cached AUR builds, file/URL
// targets); drop copies of those next to the downloaded repo packages.
int copy_local_txn_packages(meow_txn *t, const char *outdir) {
	if (!outdir || !*outdir) return 0;
	make_dirs_go_brrr(outdir, 0755);
	char buf[65536];
	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (!p->filename || !*p->filename) continue;
		if (p->filename[0] != '/' && !begins_with(p->filename, "./")) continue;
		const char *src = begins_with(p->filename, "file://") ? p->filename + 7 : p->filename;
		const char *slash = strrchr(src, '/');
		const char *base = slash ? slash + 1 : src;
		if (!base || !*base) continue;
		char dst[9000];
		if (snprintf(dst, sizeof dst, "%s/%s", outdir, base) >= (int)sizeof dst) {
			error("output path too long for %s", base);
			return -1;
		}
		if (strcmp(src, dst) == 0) continue;
		struct stat a, b;
		if (stat(src, &a) == 0 && stat(dst, &b) == 0 &&
		    a.st_dev == b.st_dev && a.st_ino == b.st_ino) continue;
		FILE *in = fopen(src, "rb");
		if (!in) {
			error("failed to read %s", src);
			return -1;
		}
		FILE *out = fopen(dst, "wb");
		if (!out) {
			fclose(in);
			error("failed to write %s", dst);
			return -1;
		}
		size_t n;
		while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
			if (fwrite(buf, 1, n, out) != n) break;
		}
		int bad = ferror(in) || ferror(out);
		fclose(in);
		if (fclose(out) != 0) bad = 1;
		if (bad) {
			unlink(dst);
			error("failed to copy %s to %s", src, dst);
			return -1;
		}
		msg("fetched %s", dst);
	}
	return 0;
}

static void format_summary_line(const char *label, long long bytes, char *out, size_t n) {
	char sz[64];
	pretty_bytes(bytes, sz, sizeof sz);
	snprintf(out, n, "%s%*s", label, (int)(24 - strlen(label)), sz);
}

int print_txn_summary(config *c, meow_txn *t, int mode) {
	long long download_job = 0, isz = 0, rsz = 0;
	int total = t->nadd + t->nrm;
	char list[16384] = "";
	int i;
	for (i = 0; i < t->nadd; i++) {
		char tmp[512];
		snprintf(tmp, sizeof tmp, "%s%s-%s ", list[0] ? " " : "", t->add[i]->name, t->add[i]->version);
		if (strlen(list) + strlen(tmp) < sizeof list) strncat(list, tmp, sizeof list - strlen(list) - 1);
		int from_cache = 0;
		if (c && c->cachedirs.n > 0 && t->add[i]->filename && *t->add[i]->filename) {
			if (t->add[i]->filename[0] == '/') {
				from_cache = is_a_file(t->add[i]->filename) != 0;
			} else {
				char cpath[4600];
				snprintf(cpath, sizeof cpath, "%s/%s", c->cachedirs.v[0], t->add[i]->filename);
				from_cache = is_a_file(cpath) != 0;
			}
		}
		if (!from_cache) download_job += t->add[i]->csize;
		isz += t->add[i]->isize;
	}
	for (i = 0; i < t->nrm; i++) {
		char tmp[512];
		snprintf(tmp, sizeof tmp, "%s%s-%s ", list[0] ? " " : "", t->rm[i]->name, t->rm[i]->version);
		if (strlen(list) + strlen(tmp) < sizeof list) strncat(list, tmp, sizeof list - strlen(list) - 1);
		rsz += t->rm[i]->isize;
	}
	msg("%sPackages (%d)%s %s", col_bold(), total, col_reset(), list);
	msg("");
	char line[128];
	if (mode == 0 || mode == 2) {
		format_summary_line("Total Download Size:", download_job, line, sizeof line);
		msg("%s", line);
		format_summary_line("Total Installed Size:", isz, line, sizeof line);
		msg("%s", line);
	}
	if (mode == 1) {
		format_summary_line("Total Removed Size:", rsz, line, sizeof line);
		msg("%s", line);
	}
	msg("");
	return 0;
}

typedef struct hook_event {
	char *op;
	char *name;
	/* File triggers need to distinguish files that are newly installed,
	 * replaced in-place, and dropped during an upgrade.  libalpm matches
	 * these against the Install, Upgrade and Remove operations
	 * respectively; treating an upgrade as a single Install event leaves
	 * stale files (notably old DKMS source trees) unhandled. */
	meow_list install_paths;
	meow_list upgrade_paths;
	meow_list remove_paths;
} hook_event;

static const meow_list *hook_event_paths(const hook_event *e, const char *op) {
	if (strcmp(op, "Install") == 0) return &e->install_paths;
	if (strcmp(op, "Upgrade") == 0) return &e->upgrade_paths;
	if (strcmp(op, "Remove") == 0) return &e->remove_paths;
	return NULL;
}

static void add_hook_path(meow_list *out, const char *rootdir, const char *rel) {
	char p[4300];
	snprintf(p, sizeof p, "%s/%s", rootdir, rel);
	if (!meow_list_has(out, p)) meow_list_add(out, p);
}

typedef struct hook_script {
	meow_list ops;
	meow_list types;
	meow_list targets;
	meow_list whens;
	meow_list execs;
	char *desc;
	int needs_targets;
} hook_script;

static void free_hook_script(hook_script *h) {
	meow_list_free(&h->ops);
	meow_list_free(&h->types);
	meow_list_free(&h->targets);
	meow_list_free(&h->whens);
	meow_list_free(&h->execs);
	free(h->desc);
}

static int parse_hook_file(const char *path, hook_script *h) {
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char line[4096];
	int in_action = 0;
	while (fgets(line, sizeof line, f)) {
		char *s = trim_whiskers(line);
		if (*s == '\0' || *s == '#') continue;
		if (*s == '[') {
			char *end = strchr(s, ']');
			if (!end) continue;
			*end = '\0';
			in_action = same_ignoring_case(trim_whiskers(s + 1), "Action");
			continue;
		}
		char *eq = strchr(s, '=');
		if (!eq) {
			if (in_action && same_ignoring_case(s, "NeedsTargets")) h->needs_targets = 1;
			continue;
		}
		*eq = '\0';
		char *key = trim_whiskers(s);
		char *val = trim_whiskers(eq + 1);
		if (in_action) {
			if (same_ignoring_case(key, "Exec")) meow_list_add(&h->execs, val);
			else if (same_ignoring_case(key, "When")) meow_list_add(&h->whens, val);
			else if (same_ignoring_case(key, "Description")) {
				free(h->desc);
				h->desc = dupe_string(val);
			}
		} else {
			if (same_ignoring_case(key, "Operation")) meow_list_add(&h->ops, val);
			else if (same_ignoring_case(key, "Type")) meow_list_add(&h->types, val);
			else if (same_ignoring_case(key, "Target")) meow_list_add(&h->targets, val);
		}
	}
	fclose(f);
	return 0;
}

static int hook_when_matches_thing(hook_script *h, int pre) {
	const char *want = pre ? "PreTransaction" : "PostTransaction";
	if (h->whens.n == 0) return pre ? 0 : 1;
	int i;
	for (i = 0; i < h->whens.n; i++) {
		if (same_ignoring_case(h->whens.v[i], want)) return 1;
	}
	return 0;
}

static char *replace_hook_vars(const char *exec, const char *targets, const char *files) {
	size_t tl = targets ? strlen(targets) : 0;
	size_t fl = files ? strlen(files) : 0;
	const char *p = exec;
	size_t n = 1;
	while (*p) {
		if (strncmp(p, "%TARGET%", 8) == 0) {
			n += tl;
			p += 8;
		} else if (strncmp(p, "%FILES%", 7) == 0) {
			n += fl;
			p += 7;
		} else {
			n++;
			p++;
		}
	}
	char *out = gimme_mem(n);
	char *o = out;
	p = exec;
	while (*p) {
		if (strncmp(p, "%TARGET%", 8) == 0) {
			if (targets) {
				memcpy(o, targets, tl);
				o += tl;
			}
			p += 8;
		} else if (strncmp(p, "%FILES%", 7) == 0) {
			if (files) {
				memcpy(o, files, fl);
				o += fl;
			}
			p += 7;
		} else {
			*o++ = *p++;
		}
	}
	*o = '\0';
	return out;
}

static int run_shell_pipe(config *c, const char *cmd, const char *stdin_data) {
	int fds[2] = {-1, -1};
	if (stdin_data && pipe(fds) != 0) stdin_data = NULL;
	pid_t pid = fork();
	if (pid < 0) {
		if (fds[0] >= 0) {
			close(fds[0]);
			close(fds[1]);
		}
		return -1;
	}
	if (pid == 0) {
		int in = fds[0];
		if (in < 0) in = open("/dev/null", O_RDONLY);
		if (in >= 0) {
			dup2(in, STDIN_FILENO);
			if (in != STDIN_FILENO) close(in);
		}
		if (fds[1] >= 0) close(fds[1]);
		chdir(c->rootdir);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (fds[0] >= 0) close(fds[0]);
	if (fds[1] >= 0) {
		if (stdin_data) {
			size_t l = strlen(stdin_data), off = 0;
			while (off < l) {
				ssize_t w = write(fds[1], stdin_data + off, l - off);
				if (w <= 0) break;
				off += (size_t)w;
			}
		}
		close(fds[1]);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) break;
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return -1;
}

static pkg *find_local_for_hook(const char *name) {
	pkg *p = find_local_pkg(name);
	if (p) return p;
	/* During post-transaction hooks the old local-db index entry is already
	 * gone, but the package object is still in g_installed_pkgs until the final
	 * reload.  Keep using it so upgrade path categories remain correct. */
	int i;
	for (i = 0; i < g_n_installed; i++) {
		if (g_installed_pkgs[i]->name && strcmp(g_installed_pkgs[i]->name, name) == 0) return g_installed_pkgs[i];
	}
	return NULL;
}

static void prune_stale_dkms(config *c) {
	char base[4096];
	snprintf(base, sizeof base, "%s/var/lib/dkms", c->rootdir);
	DIR *md = opendir(base);
	if (!md) return;
	struct dirent *me;
	while ((me = readdir(md)) != NULL) {
		if (me->d_name[0] == '.') continue;
		char moddir[4300];
		snprintf(moddir, sizeof moddir, "%s/%s", base, me->d_name);
		if (!is_a_folder(moddir)) continue;
		DIR *vd = opendir(moddir);
		if (!vd) continue;
		struct dirent *ve;
		while ((ve = readdir(vd)) != NULL) {
			if (ve->d_name[0] == '.') continue;
			char verdir[4400], src[4500];
			snprintf(verdir, sizeof verdir, "%s/%s", moddir, ve->d_name);
			if (!is_a_folder(verdir)) continue;
			snprintf(src, sizeof src, "%s/source", verdir);
			struct stat lst;
			if (lstat(src, &lst) != 0 || !S_ISLNK(lst.st_mode)) continue;
			struct stat st;
			if (stat(src, &st) == 0) continue;
			/* dkms leaves a dangling "source" symlink after a package
			 * upgrade removes the old /usr/src tree.  Such entries make
			 * every later dkms invocation fail before it even reaches the
			 * package being installed, so clear just those trees. */
			warn("removing stale DKMS tree %s/%s (source link target is missing)",
			     me->d_name, ve->d_name);
			yeet_path(verdir);
		}
		closedir(vd);
	}
	closedir(md);
}

// pacman hooks, but nya-flavored. match operations/paths, run shell, hope for the best.
int run_hooks(config *c, meow_txn *t, int pre) {
	if (pre) prune_stale_dkms(c);
	int nevents = t->nadd + t->nrm;
	if (nevents == 0) return 0;
	hook_event *ev = gimme_zeroed_mem(nevents, sizeof *ev);
	int ei = 0;
	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		ev[ei].op = dupe_string(p->is_upgrade ? "Upgrade" : "Install");
		ev[ei].name = dupe_string(p->name);
		pkg *old = p->is_upgrade ? find_local_for_hook(p->name) : NULL;
		meow_map *oldset = NULL, *newset = NULL;
		int j;
		if (old) {
			/* Light DB loads do not read file lists; hooks still need the
			 * old package's paths to clean up superseded files (DKMS
			 * source trees in particular). */
			if (!old->files_loaded) load_local_pkg_files(c, old);
			oldset = new_meow_map(old->files.n * 2 + 16);
			for (j = 0; j < old->files.n; j++) meow_map_put(oldset, old->files.v[j], (void *)1);
		}
		if (old && p->files.n) {
			newset = new_meow_map(p->files.n * 2 + 16);
			for (j = 0; j < p->files.n; j++) meow_map_put(newset, p->files.v[j], (void *)1);
		}
		for (j = 0; j < p->files.n; j++) {
			/* A path present in both old and new package is an upgrade
			 * trigger; a path only in the new package is an install. */
			if (oldset && meow_map_has(oldset, p->files.v[j]))
				add_hook_path(&ev[ei].upgrade_paths, c->rootdir, p->files.v[j]);
			else
				add_hook_path(&ev[ei].install_paths, c->rootdir, p->files.v[j]);
		}
		if (old) {
			for (j = 0; j < old->files.n; j++) {
				if (newset && meow_map_has(newset, old->files.v[j])) continue;
				add_hook_path(&ev[ei].remove_paths, c->rootdir, old->files.v[j]);
			}
			meow_map_free(oldset);
			meow_map_free(newset);
		}
		ei++;
	}
	for (i = 0; i < t->nrm; i++) {
		ev[ei].op = dupe_string("Remove");
		ev[ei].name = dupe_string(t->rm[i]->name);
		int j;
		for (j = 0; j < t->rm[i]->files.n; j++)
			add_hook_path(&ev[ei].remove_paths, c->rootdir, t->rm[i]->files.v[j]);
		ei++;
	}
	const char *hdirs[2] = {"/usr/share/libalpm/hooks", "/etc/pacman.d/hooks"};
	meow_list hooks_s;
	memset(&hooks_s, 0, sizeof hooks_s);
	int h;
	for (h = 0; h < 2; h++) {
		char hroot[4096];
		snprintf(hroot, sizeof hroot, "%s%s", c->rootdir, hdirs[h]);
		DIR *d = opendir(hroot);
		if (!d) continue;
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			size_t download_job = strlen(de->d_name);
			if (download_job < 6 || strcmp(de->d_name + download_job - 5, ".hook") != 0) continue;
			char hpath[4200];
			snprintf(hpath, sizeof hpath, "%s/%s", hroot, de->d_name);
			hook_script hf;
			memset(&hf, 0, sizeof hf);
			if (parse_hook_file(hpath, &hf) != 0 || !hook_when_matches_thing(&hf, pre)) {
				free_hook_script(&hf);
			continue;
		}
		int matched = 0;
		int k;
		for (k = 0; k < nevents && !matched; k++) {
			int o2;
			for (o2 = 0; o2 < hf.ops.n && !matched; o2++) {
				const char *hop = hf.ops.v[o2];
				int t2;
				for (t2 = 0; t2 < hf.types.n && !matched; t2++) {
					if (same_ignoring_case(hf.types.v[t2], "Package")) {
						if (strcmp(ev[k].op, hop) != 0) continue;
						int g;
						for (g = 0; g < hf.targets.n && !matched; g++) {
							if (fnmatch(hf.targets.v[g], ev[k].name, 0) == 0) matched = 1;
						}
					} else {
						const meow_list *paths = hook_event_paths(&ev[k], hop);
						if (!paths) continue;
						int g;
						for (g = 0; g < hf.targets.n && !matched; g++) {
							int p2;
							for (p2 = 0; p2 < paths->n && !matched; p2++) {
								const char *rel = paths->v[p2] + strlen(c->rootdir);
								while (*rel == '/') rel++;
								if (fnmatch(hf.targets.v[g], rel, 0) == 0) matched = 1;
							}
						}
					}
				}
			}
		}
		free_hook_script(&hf);
		if (matched) meow_list_add(&hooks_s, hpath);
		}
		closedir(d);
	}
	if (hooks_s.n > 1) {
		int x;
		for (x = 0; x < hooks_s.n; x++) {
			int y;
			for (y = x + 1; y < hooks_s.n; y++) {
				const char *ax = strrchr(hooks_s.v[x], '/') + 1;
				const char *by = strrchr(hooks_s.v[y], '/') + 1;
				if (strcmp(ax, by) > 0) {
					char *tmp = hooks_s.v[x];
					hooks_s.v[x] = hooks_s.v[y];
					hooks_s.v[y] = tmp;
				}
			}
		}
	}
	if (hooks_s.n > 0) {
		msg("Running %s hooks...", pre ? "pre-transaction" : "post-transaction");
		int seq = 0;
		for (h = 0; h < hooks_s.n; h++) {
			hook_script hf;
			memset(&hf, 0, sizeof hf);
			if (parse_hook_file(hooks_s.v[h], &hf) != 0) {
				free_hook_script(&hf);
				continue;
			}
			meow_list targets_s;
			memset(&targets_s, 0, sizeof targets_s);
			meow_list files_s;
			memset(&files_s, 0, sizeof files_s);
			meow_list files_rel_s;
			memset(&files_rel_s, 0, sizeof files_rel_s);
			int matched = 0;
			int k;
			for (k = 0; k < nevents; k++) {
				int o2;
				for (o2 = 0; o2 < hf.ops.n; o2++) {
					const char *hop = hf.ops.v[o2];
					int t2;
					for (t2 = 0; t2 < hf.types.n; t2++) {
						if (same_ignoring_case(hf.types.v[t2], "Package")) {
							if (strcmp(ev[k].op, hop) != 0) continue;
							int g;
							for (g = 0; g < hf.targets.n; g++) {
								if (fnmatch(hf.targets.v[g], ev[k].name, 0) == 0) {
									if (!meow_list_has(&targets_s, ev[k].name)) meow_list_add(&targets_s, ev[k].name);
									matched = 1;
								}
							}
						} else {
							const meow_list *paths = hook_event_paths(&ev[k], hop);
							if (!paths) continue;
							int g;
							for (g = 0; g < hf.targets.n; g++) {
								int p2;
								for (p2 = 0; p2 < paths->n; p2++) {
									const char *rel = paths->v[p2] + strlen(c->rootdir);
									while (*rel == '/') rel++;
									if (fnmatch(hf.targets.v[g], rel, 0) == 0) {
										if (!meow_list_has(&files_s, paths->v[p2])) meow_list_add(&files_s, paths->v[p2]);
										if (!meow_list_has(&files_rel_s, rel)) meow_list_add(&files_rel_s, rel);
										matched = 1;
									}
								}
							}
						}
					}
				}
			}
			if (matched && hf.execs.n > 0) {
				char tbuf[8192] = "";
				char *fbuf = NULL;
				char *payload = NULL;
				int x;
				size_t flen = 0;
				for (x = 0; x < files_s.n; x++) flen += strlen(files_s.v[x]) + 1;
				fbuf = gimme_mem(flen + 1);
				size_t foff = 0;
				for (x = 0; x < targets_s.n; x++) {
					if (tbuf[0]) strncat(tbuf, " ", sizeof tbuf - strlen(tbuf) - 1);
					strncat(tbuf, targets_s.v[x], sizeof tbuf - strlen(tbuf) - 1);
				}
				for (x = 0; x < files_s.n; x++) {
					size_t l = strlen(files_s.v[x]);
					memcpy(fbuf + foff, files_s.v[x], l);
					foff += l;
					fbuf[foff++] = '\n';
				}
				fbuf[foff] = '\0';
				if (hf.needs_targets) {
					size_t plen = 1;
					for (x = 0; x < files_rel_s.n; x++) plen += strlen(files_rel_s.v[x]) + 1;
					for (x = 0; x < targets_s.n; x++) plen += strlen(targets_s.v[x]) + 1;
					payload = gimme_mem(plen);
					char *pp = payload;
					for (x = 0; x < files_rel_s.n; x++) {
						size_t l = strlen(files_rel_s.v[x]);
						memcpy(pp, files_rel_s.v[x], l);
						pp += l;
						*pp++ = '\n';
					}
					for (x = 0; x < targets_s.n; x++) {
						size_t l = strlen(targets_s.v[x]);
						memcpy(pp, targets_s.v[x], l);
						pp += l;
						*pp++ = '\n';
					}
					*pp = '\0';
				}
				const char *base = strrchr(hooks_s.v[h], '/');
				base = base ? base + 1 : hooks_s.v[h];
				printf("(%d/%d) %s...\n", ++seq, hooks_s.n, hf.desc ? hf.desc : base);
				int e2;
				for (e2 = 0; e2 < hf.execs.n; e2++) {
					char *cmd = replace_hook_vars(hf.execs.v[e2], tbuf, fbuf);
					run_shell_pipe(c, cmd, payload);
					free(cmd);
				}
				free(payload);
				free(fbuf);
			}
			meow_list_free(&targets_s);
			meow_list_free(&files_s);
			meow_list_free(&files_rel_s);
			free_hook_script(&hf);
		}
		meow_list_free(&hooks_s);
	}
	for (i = 0; i < nevents; i++) {
		free(ev[i].op);
		free(ev[i].name);
		meow_list_free(&ev[i].install_paths);
		meow_list_free(&ev[i].upgrade_paths);
		meow_list_free(&ev[i].remove_paths);
	}
	free(ev);
	return 0;
}

// lock -> hooks -> remove -> install deps -> install explicit -> hooks
// -> driver stuff -> world -> unlock. do not reorder this without coffee.
int commit_the_chaos(config *c, meow_txn *t) {
	if (t->nadd == 0 && t->nrm == 0) return 0;
	if (lock_the_db(c) != 0) return -1;
	log_thing("transaction started");
	run_hooks(c, t, 1);
	int i;
	for (i = 0; i < t->nrm; i++) {
		msg("%s(%d/%d) removing %s%s", col_green(), i + 1, t->nrm + t->nadd, t->rm[i]->name, col_reset());
		if (yeet_pkg(c, t->rm[i], t->nosave) != 0) {
			unlock_the_db();
			return -1;
		}
	}
	int seq = 1;
	char label[512];
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (!p->is_dep && p->reason != 1) continue;
		snprintf(label, sizeof label, "%s(%d/%d) %s %s%s", col_green(), seq++, t->nrm + t->nadd,
		         p->is_reinstall ? "reinstalling" : p->is_upgrade ? "upgrading" : "installing", p->name, col_reset());
		if (install_meowpkg(c, p, t, label) != 0) {
			unlock_the_db();
			return -1;
		}
	}
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (p->is_dep || p->reason == 1) continue;
		snprintf(label, sizeof label, "%s(%d/%d) %s %s%s", col_green(), seq++, t->nrm + t->nadd,
		         p->is_reinstall ? "reinstalling" : p->is_upgrade ? "upgrading" : "installing", p->name, col_reset());
		if (install_meowpkg(c, p, t, label) != 0) {
			unlock_the_db();
			return -1;
		}
	}
	run_hooks(c, t, 0);
	poke_drivers(c, t);
	log_thing("transaction completed");
	unlock_the_db();
	world_add_things(c, t);
	world_remove_things(c, t);
	g_n_installed = 0;
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	load_local_db(c);
	return 0;
}

int install_one_file(config *c, const char *path) {
	pkg *p = new_meowpkg("aur");
	p->filename = dupe_string(path);
	if (sniff_pkg_archive(c, path, p) != 0) {
		free_meowpkg(p);
		return -1;
	}
	meow_txn dummy;
	memset(&dummy, 0, sizeof dummy);
	txn_add_thing(&dummy, p);
	run_hooks(c, &dummy, 1);
	char label[512];
	snprintf(label, sizeof label, "installing %s", p->name);
	int rc = install_meowpkg(c, p, &dummy, label);
	run_hooks(c, &dummy, 0);
	poke_drivers(c, &dummy);
	g_n_installed = 0;
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	load_local_db(c);
	free_txn_thing(&dummy);
	free_meowpkg(p);
	return rc;
}
