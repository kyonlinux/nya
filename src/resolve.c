// resolve.c — the cat decides what goes in the transaction.
// dependencies, provides, conflicts, replacements, recursive removal. this is the brain.

#include "nya.h"

static void free_prov_map(meow_map *m) {
	if (!m) return;
	int i;
	for (i = 0; i < m->n; i++) {
		meow_map_node *node = m->buckets[i];
		while (node) {
			meow_list_free((meow_list *)node->v);
			free(node->v);
			node = node->next;
		}
	}
	meow_map_free(m);
}

static void put_prov_map(meow_map **m, const char *key, const char *pkgname) {
	if (!key || !key[0]) return;
	if (!*m) *m = new_meow_map(1 << 10);
	meow_list *l = meow_map_get(*m, key);
	if (!l) {
		l = gimme_zeroed_mem(1, sizeof *l);
		meow_map_put(*m, key, l);
	}
	if (!meow_list_has(l, pkgname)) meow_list_add(l, pkgname);
}

static void index_txn_pkg(meow_map **names, meow_map **provs, pkg *p) {
	int j;
	if (!p->name) return;
	if (!*names) *names = new_meow_map(1 << 10);
	if (!meow_map_has(*names, p->name)) meow_map_put(*names, p->name, p);
	for (j = 0; j < p->provides.n; j++) {
		char nm[512];
		prov_key(p->provides.v[j], nm, sizeof nm);
		put_prov_map(provs, nm, p->name);
	}
}

void start_txn_thing(meow_txn *t, config *c) {
	memset(t, 0, sizeof *t);
	t->c = c;
}

void free_txn_thing(meow_txn *t) {
	free(t->add);
	free(t->rm);
	meow_map_free(t->add_name);
	free_prov_map(t->add_prov);
	meow_map_free(t->rm_name);
	free_prov_map(t->rm_prov);
	memset(t, 0, sizeof *t);
}

void txn_add_thing(meow_txn *t, pkg *p) {
	if (p->name) {
		if (t->add_name && meow_map_has(t->add_name, p->name)) return;
	} else {
		int i;
		for (i = 0; i < t->nadd; i++) {
			if (t->add[i] == p) return;
		}
	}
	t->add = grow_mem(t->add, (t->nadd + 1) * sizeof(pkg *));
	t->add[t->nadd++] = p;
	index_txn_pkg(&t->add_name, &t->add_prov, p);
}

void txn_rm_thing(meow_txn *t, pkg *p) {
	int i;
	for (i = 0; i < t->nrm; i++) {
		if (t->rm[i] == p) return;
	}
	t->rm = grow_mem(t->rm, (t->nrm + 1) * sizeof(pkg *));
	t->rm[t->nrm++] = p;
	index_txn_pkg(&t->rm_name, &t->rm_prov, p);
}

static int in_rm(meow_txn *t, const char *name) {
	if (t->rm_name) return meow_map_has(t->rm_name, name);
	int i;
	for (i = 0; i < t->nrm; i++) {
		if (t->rm[i]->name && strcmp(t->rm[i]->name, name) == 0) return 1;
	}
	return 0;
}

static int in_add(meow_txn *t, const char *name) {
	if (t->add_name) return meow_map_has(t->add_name, name);
	int i;
	for (i = 0; i < t->nadd; i++) {
		if (t->add[i]->name && strcmp(t->add[i]->name, name) == 0) return 1;
	}
	return 0;
}

static int installed_thing_matches(meow_txn *t, const dep_thing *dep) {
	pkg *p = find_local_pkg(dep->name);
	if (p && !in_rm(t, p->name) && meowpkg_matches_dep(p, dep)) return 1;
	meow_list *provs = local_providers(dep->name);
	if (provs) {
		int i;
		for (i = 0; i < provs->n; i++) {
			pkg *q = find_local_pkg(provs->v[i]);
			if (!q || in_rm(t, q->name)) continue;
			if (meowpkg_matches_dep(q, dep)) return 1;
		}
		return 0;
	}
	int i;
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (in_rm(t, l->name)) continue;
		if (meowpkg_matches_dep(l, dep)) return 1;
	}
	return 0;
}

static int list_thing_matches(meow_map *names, meow_map *provs, const dep_thing *dep) {
	if (!names) return 0;
	pkg *p = meow_map_get(names, dep->name);
	if (p && meowpkg_matches_dep(p, dep)) return 1;
	if (provs) {
		meow_list *l = meow_map_get(provs, dep->name);
		if (l) {
			int i;
			for (i = 0; i < l->n; i++) {
				pkg *q = meow_map_get(names, l->v[i]);
				if (q && meowpkg_matches_dep(q, dep)) return 1;
			}
		}
	}
	return 0;
}

static int add_thing_matches(meow_txn *t, const dep_thing *dep) {
	return list_thing_matches(t->add_name, t->add_prov, dep);
}

static int rm_thing_matches(meow_txn *t, const dep_thing *dep) {
	return list_thing_matches(t->rm_name, t->rm_prov, dep);
}

static pkg *find_sync_provider_versioned(const char *name, const dep_thing *dep);

// exact name first, then versioned, then provides. dependency detective mode.
static pkg *find_sync_provider(const dep_thing *dep) {
	/* Prefer the exact package name, but honour version constraints.  The
	 * sync DB may contain several versions of a package (e.g. extra and an
	 * overlay repo), and blindly returning the first one can pull in a
	 * version that does not satisfy a pinned dependency. */
	pkg *exact = find_sync_pkg(dep->name);
	if (exact && meowpkg_matches_dep(exact, dep)) return exact;
	pkg *versioned = find_sync_provider_versioned(dep->name, dep);
	if (versioned) return versioned;
	meow_list *provs = sync_providers(dep->name);
	if (provs) {
		int i;
		for (i = 0; i < provs->n; i++) {
			pkg *q = find_sync_pkg(provs->v[i]);
			if (q && meowpkg_matches_dep(q, dep)) return q;
		}
	}
	int i;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		if (meowpkg_matches_dep(g_repo_pkgs[i], dep)) return g_repo_pkgs[i];
	}
	return NULL;
}

static pkg *find_sync_provider_versioned(const char *name, const dep_thing *dep) {
	int i;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		pkg *p = g_repo_pkgs[i];
		if (p->name && strcmp(p->name, name) == 0) {
			if (dep_thing_matches(dep, p->name, p->version)) return p;
		}
	}
	return NULL;
}

/* A dependency that isn't in any sync DB may still live in the AUR. Build it
 * straight into the current transaction so the rest of the dependency walk
 * sees it like any other queued package. The in-progress guard stops a
 * repo <-> AUR dependency cycle from building the same package forever. */
static meow_list g_aur_dep_in_progress;

static void pop_aur_dep_guard(const char *name) {
	int i;
	for (i = 0; i < g_aur_dep_in_progress.n; i++) {
		if (strcmp(g_aur_dep_in_progress.v[i], name) == 0) {
			free(g_aur_dep_in_progress.v[i]);
			g_aur_dep_in_progress.v[i] = g_aur_dep_in_progress.v[g_aur_dep_in_progress.n - 1];
			g_aur_dep_in_progress.n--;
			return;
		}
	}
}

static int try_aur_dep(config *c, const dep_thing *dep, meow_txn *t) {
	if (!c->aur || !dep->name || !*dep->name) return -1;
	if (meow_list_has(&g_aur_dep_in_progress, dep->name)) return -1;
	meow_list_add(&g_aur_dep_in_progress, dep->name);
	int before = t->nadd;
	int rc = build_install_aur(c, dep->name, t);
	pop_aur_dep_guard(dep->name);
	if (rc != 0 || t->nadd <= before) return -1;
	pkg *p = t->add[t->nadd - 1];
	p->is_dep = 1;
	p->reason = 1;
	return 0;
}

static int is_ignored(config *c, pkg *p) {
	int i;
	for (i = 0; i < c->ignorepkg.n; i++) {
		if (fnmatch(c->ignorepkg.v[i], p->name, 0) == 0) return 1;
	}
	for (i = 0; i < c->ignoregrp.n; i++) {
		int j;
		for (j = 0; j < p->groups.n; j++) {
			if (fnmatch(c->ignoregrp.v[i], p->groups.v[j], 0) == 0) return 1;
		}
	}
	return 0;
}

static int is_holdpkg(config *c, const char *name) {
	int i;
	for (i = 0; i < c->holdpkg.n; i++) {
		if (strcmp(c->holdpkg.v[i], name) == 0) return 1;
	}
	return 0;
}

static int looks_like_file(const char *s) {
	if (s[0] == '/' || begins_with(s, "./") || begins_with(s, "file://") ||
	    begins_with(s, "http://") || begins_with(s, "https://"))
		return 1;
	if (ends_with(s, ".pkg.tar.zst") || ends_with(s, ".pkg.tar.xz") ||
	    ends_with(s, ".pkg.tar.gz") || ends_with(s, ".pkg.tar"))
		return 1;
	return 0;
}

static int group_members(config *c, const char *group, meow_list *out) {
	(void)c;
	int i;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		int j;
		for (j = 0; j < g_repo_pkgs[i]->groups.n; j++) {
			if (strcmp(g_repo_pkgs[i]->groups.v[j], group) == 0) {
				if (!meow_list_has(out, g_repo_pkgs[i]->name)) meow_list_add(out, g_repo_pkgs[i]->name);
			}
		}
	}
	return out->n;
}

static int local_group_members(const char *group, meow_list *out) {
	int i;
	for (i = 0; i < g_n_installed; i++) {
		int j;
		for (j = 0; j < g_installed_pkgs[i]->groups.n; j++) {
			if (strcmp(g_installed_pkgs[i]->groups.v[j], group) == 0) {
				if (!meow_list_has(out, g_installed_pkgs[i]->name)) meow_list_add(out, g_installed_pkgs[i]->name);
			}
		}
	}
	return out->n;
}

// worklist time. every new dep gets appended and processed until the list stops growing.
int plan_install(config *c, const char **targets, int ntargets, meow_txn *t, meow_list *notfound) {
	int ti;
	for (ti = 0; ti < ntargets; ti++) {
		const char *target = targets[ti];
		if (looks_like_file(target)) {
			char path[4096];
			if (begins_with(target, "file://")) {
				snprintf(path, sizeof path, "%s", target + 7);
			} else if (begins_with(target, "http://") || begins_with(target, "https://")) {
				if (c->cachedirs.n == 0) {
					error("no cache directory configured");
					return -1;
				}
				char cdir[4096];
				snprintf(cdir, sizeof cdir, "%s", c->cachedirs.v[0]);
				make_dirs_go_brrr(cdir, 0755);
				char basename[512];
				char urlbuf[4096];
				snprintf(urlbuf, sizeof urlbuf, "%s", target);
				char *q = strpbrk(urlbuf, "?#");
				if (q) *q = '\0';
				const char *slash = strrchr(urlbuf, '/');
				const char *base = slash ? slash + 1 : urlbuf;
				if (!base || !*base) base = "downloaded.pkg.tar.zst";
				snprintf(basename, sizeof basename, "%s", base);
				snprintf(path, sizeof path, "%s/%s", cdir, basename);
				if (!is_a_file(path)) {
					msg("downloading %s", target);
					if (download_url_thing(c, target, path) != 0) {
						unlink(path);
						return -1;
					}
				}
			} else {
				snprintf(path, sizeof path, "%s", target);
			}
			pkg *p = new_meowpkg("local");
			p->filename = dupe_string(path);
			if (sniff_pkg_archive(c, path, p) != 0) {
				free_meowpkg(p);
				return -1;
			}
			p->is_url = 1;
			if (p->csize == 0) p->csize = 0;
			txn_add_thing(t, p);
			continue;
		}
		const char *repofilter = NULL;
		char repobuf[256];
		const char *name = target;
		if (target[0] != '/' && strchr(target, '/')) {
			const char *slash = strchr(target, '/');
			size_t rl = slash - target;
			if (rl >= sizeof repobuf) rl = sizeof repobuf - 1;
			memcpy(repobuf, target, rl);
			repobuf[rl] = '\0';
			repofilter = repobuf;
			name = slash + 1;
		}
		dep_thing dep;
		parse_dep_thing(name, &dep);
		pkg *p = NULL;
		if (dep.mod) {
			p = find_sync_provider_versioned(dep.name, &dep);
			if (!p) {
				error("target not found: %s", target);
				free_dep_thing(&dep);
				return -1;
			}
		} else {
			p = find_sync_pkg_exact(repofilter, dep.name);
			if (!p) {
				int bi;
				for (bi = 0; bi < g_n_repo_pkgs; bi++) {
					if (g_repo_pkgs[bi]->base && strcmp(g_repo_pkgs[bi]->base, dep.name) == 0 &&
					    (!repofilter || (g_repo_pkgs[bi]->repo && strcmp(g_repo_pkgs[bi]->repo, repofilter) == 0))) {
						p = g_repo_pkgs[bi];
						break;
					}
				}
			}
			if (!p) {
				meow_list members;
				memset(&members, 0, sizeof members);
				if (group_members(c, dep.name, &members) > 0) {
					int m;
					for (m = 0; m < members.n; m++) {
						pkg *gp = find_sync_pkg(members.v[m]);
						if (gp) txn_add_thing(t, gp);
					}
					meow_list_free(&members);
					free_dep_thing(&dep);
					continue;
				}

				int done = 0;
				int i;
				for (i = 0; i < c->pkgorder.n; i++) {
					const char *src = c->pkgorder.v[i];
					if (strcmp(src, "repos") == 0) {
						if (p) { done = 1; break; }
					} else if (strcmp(src, "hosts") == 0) {
						if (!done && try_install_host(c, dep.name) == 0) done = 1;
					} else if (strcmp(src, "aur") == 0) {
						if (!done && c->aur && build_install_aur(c, dep.name, t) == 0) done = 1;
				} else if (strcmp(src, "nix") == 0) {
					if (!done && c->nix && install_nix(c, dep.name) == 0) done = 1;
					} else if (strcmp(src, "flatpak") == 0) {
						if (!done && flatpak_is_here()) {
							char *fpname = dupe_string(dep.name);
							if (fpname[0] == 'o' && fpname[1] == 'r' && fpname[2] == 'g' && !strchr(fpname + 3, '.')) {
								char *dot = strchr(fpname, '.');
								if (dot) *dot = '/';
							}
							char **fpargs = gimme_zeroed_mem(3, sizeof *fpargs);
							fpargs[0] = (char *)"install";
							fpargs[1] = fpname;
							if (run_flatpak(2, fpargs) == 0) {
								msg("installed %s via flatpak", dep.name);
								free(fpname);
								free(fpargs);
								done = 1;
								continue;
							}
							free(fpname);
							free(fpargs);
						}
					}
					if (done) break;
				}
				if (done) {
					free_dep_thing(&dep);
					continue;
				}
				if (notfound) {
					meow_list_add(notfound, dep.name);
					free_dep_thing(&dep);
					continue;
				}
				error("target not found: %s", target);
				free_dep_thing(&dep);
				return -1;
			}
			if (repofilter && strcmp(p->repo, repofilter) != 0) {
				error("target not found: %s", target);
				free_dep_thing(&dep);
				return -1;
			}
		}
		free_dep_thing(&dep);
		txn_add_thing(t, p);
	}
	int idx = 0;
	while (idx < t->nadd) {
		pkg *p = t->add[idx++];
		int di;
		for (di = 0; di < p->depends.n; di++) {
			dep_thing dep;
			parse_dep_thing(p->depends.v[di], &dep);
			if (dep.mod && strchr(dep.name, ':')) {
				char *colon = strchr(dep.name, ':');
				*colon = '\0';
			}
			if (installed_thing_matches(t, &dep)) {
				free_dep_thing(&dep);
				continue;
			}
			if (add_thing_matches(t, &dep)) {
				free_dep_thing(&dep);
				continue;
			}
			pkg *prov = find_sync_provider(&dep);
			if (!prov) {
				if (try_aur_dep(c, &dep, t) == 0) {
					free_dep_thing(&dep);
					continue;
				}
				error("unable to satisfy dependency '%s' required by %s", p->depends.v[di], p->name);
				free_dep_thing(&dep);
				return -1;
			}
			if (!in_add(t, prov->name)) {
				prov->is_dep = 1;
				prov->reason = 1;
				txn_add_thing(t, prov);
			}
			free_dep_thing(&dep);
		}
	}
	for (idx = 0; idx < t->nadd; idx++) {
		pkg *p = t->add[idx];
		pkg *l = find_local_pkg(p->name);
		if (l) {
			if (version_fight(l->version, p->version) >= 0) {
				if (p->is_dep) {
					pkg *tmp = t->add[idx];
					t->add[idx] = t->add[t->nadd - 1];
					t->add[t->nadd - 1] = tmp;
					t->nadd--;
					idx--;
					continue;
				}

				p->is_upgrade = 1;
				p->is_reinstall = 1;
				p->reason = l->reason;
				continue;
			}
			p->is_upgrade = 1;
			p->reason = l->reason;
		}
	}
	return 0;
}

static int replaced_by_new_thing(meow_txn *t, pkg *l) {
	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *a = t->add[i];
		int j;
		for (j = 0; j < a->replaces.n; j++) {
			dep_thing meow_reader;
			parse_dep_thing(a->replaces.v[j], &meow_reader);
			int m = meowpkg_matches_dep(l, &meow_reader);
			free_dep_thing(&meow_reader);
			if (m) return 1;
		}
	}
	return 0;
}

// if two packages hate each other, somebody gets removed.
static int check_txn_conflicts(config *c, meow_txn *t) {
	(void)c;
	int i, j;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		for (j = 0; j < p->conflicts.n; j++) {
			dep_thing cd;
			parse_dep_thing(p->conflicts.v[j], &cd);
			int k;
			for (k = 0; k < g_n_installed; k++) {
				pkg *l = g_installed_pkgs[k];
				if (strcmp(l->name, p->name) == 0) continue;
				if (in_rm(t, l->name)) continue;
				if (!meowpkg_matches_dep(l, &cd)) continue;
				if (replaced_by_new_thing(t, l)) continue;
				if (in_add(t, l->name)) {
					error("failed to prepare transaction (conflicting packages)");
					error("%s conflicts with %s", l->name, p->name);
					free_dep_thing(&cd);
					return -1;
				}
				/* Pacman offers to remove the conflicting package.  Do the
				 * same here; the final transaction prompt still applies. */
				txn_rm_thing(t, l);
				msg("%sremoving %s due to conflict with %s%s", col_green(), l->name, p->name, col_reset());
			}
			free_dep_thing(&cd);
		}
		for (j = 0; j < p->replaces.n; j++) {
			dep_thing meow_reader;
			parse_dep_thing(p->replaces.v[j], &meow_reader);
			int k;
			for (k = 0; k < g_n_installed; k++) {
				pkg *l = g_installed_pkgs[k];
				if (strcmp(l->name, p->name) == 0) continue;
				if (in_rm(t, l->name)) continue;
				if (meowpkg_matches_dep(l, &meow_reader)) {
					txn_rm_thing(t, l);
					msg("%sreplacing %s with %s%s", col_green(), l->name, p->name, col_reset());
				}
			}
			free_dep_thing(&meow_reader);
		}
		/* The installed package may declare the conflict in the other
		 * direction (e.g. nvidia-open-dkms Conflicts nvidia-open). */
		int k;
		for (k = 0; k < g_n_installed; k++) {
			pkg *l = g_installed_pkgs[k];
			if (!l->name || strcmp(l->name, p->name) == 0) continue;
			if (in_rm(t, l->name) || in_add(t, l->name)) continue;
			int lc;
			int conflicting = 0;
			for (lc = 0; lc < l->conflicts.n && !conflicting; lc++) {
				dep_thing cd;
				parse_dep_thing(l->conflicts.v[lc], &cd);
				if (meowpkg_matches_dep(p, &cd)) conflicting = 1;
				free_dep_thing(&cd);
			}
			if (conflicting) {
				txn_rm_thing(t, l);
				msg("%sremoving %s due to conflict with %s%s", col_green(), l->name, p->name, col_reset());
			}
		}
	}
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (in_rm(t, l->name)) continue;
		if (in_add(t, l->name)) continue;
		int j;
		for (j = 0; j < l->depends.n; j++) {
			dep_thing dep;
			parse_dep_thing(l->depends.v[j], &dep);
			if (dep.mod && strchr(dep.name, ':')) {
				char *colon = strchr(dep.name, ':');
				*colon = '\0';
			}
			if (rm_thing_matches(t, &dep) && !add_thing_matches(t, &dep)) {
				error("failed to prepare transaction (could not satisfy dependencies)");
				error("removing %s breaks dependency '%s' required by %s", t->rm[0]->name, l->depends.v[j], l->name);
				free_dep_thing(&dep);
				return -1;
			}
			free_dep_thing(&dep);
		}
	}
	return 0;
}

int scan_txn_archives(config *c, meow_txn *t) {
	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (p->files.n > 0 && p->mtree_data) continue;
		if (!p->filename) {
			error("no package file for %s", p->name);
			return -1;
		}
		if (sniff_pkg_archive(c, p->filename, p) != 0) return -1;
	}
	return 0;
}

int check_file_conflicts(config *c, meow_txn *t) {
	int i, j;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		for (j = 0; j < p->files.n; j++) {
			const char *f = p->files.v[j];
			size_t fl = strlen(f);
			if (fl > 0 && f[fl - 1] == '/') continue;
			if (file_has_other_owner(f, p->name)) continue;
			const char *owner = owner_of_file(f);
			if (owner && strcmp(owner, p->name) != 0 && !in_rm(t, owner) && !in_add(t, owner)) {
				if (g_yolo_mode) continue;
				error("failed to prepare transaction (conflicting files)");
				error("%s: %s exists in filesystem (owned by %s)", p->name, f, owner);
				return -1;
			}
			char rooted[4096];
			snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, f);
			if (lstat(rooted, &(struct stat){0}) == 0) {
				if (owner && strcmp(owner, p->name) == 0) continue;
				if (owner && in_rm(t, owner)) continue;
				if (!owner) {
					if (g_yolo_mode) continue;
					error("failed to prepare transaction (conflicting files)");
					error("%s: %s exists in filesystem", p->name, f);
					return -1;
				}
			}
		}
	}
	return 0;
}

static void reindex_txn_thing(meow_txn *t) {
	meow_map_free(t->add_name);
	free_prov_map(t->add_prov);
	meow_map_free(t->rm_name);
	free_prov_map(t->rm_prov);
	t->add_name = NULL;
	t->add_prov = NULL;
	t->rm_name = NULL;
	t->rm_prov = NULL;
	int i;
	for (i = 0; i < t->nadd; i++) index_txn_pkg(&t->add_name, &t->add_prov, t->add[i]);
	for (i = 0; i < t->nrm; i++) index_txn_pkg(&t->rm_name, &t->rm_prov, t->rm[i]);
}

int prepare_txn_thing(config *c, meow_txn *t) {
	(void)c;
	reindex_txn_thing(t);
	int idx = 0;
	while (idx < t->nadd) {
		pkg *p = t->add[idx++];
		int di;
		for (di = 0; di < p->depends.n; di++) {
			dep_thing dep;
			parse_dep_thing(p->depends.v[di], &dep);
			if (dep.mod && strchr(dep.name, ':')) {
				char *colon = strchr(dep.name, ':');
				*colon = '\0';
			}
			if (installed_thing_matches(t, &dep)) {
				free_dep_thing(&dep);
				continue;
			}
			if (add_thing_matches(t, &dep)) {
				free_dep_thing(&dep);
				continue;
			}
			pkg *prov = find_sync_provider(&dep);
			if (!prov) {
				if (try_aur_dep(c, &dep, t) == 0) {
					free_dep_thing(&dep);
					continue;
				}
				error("unable to satisfy dependency '%s' required by %s", p->depends.v[di], p->name);
				free_dep_thing(&dep);
				return -1;
			}
			if (!in_add(t, prov->name)) {
				prov->is_dep = 1;
				prov->reason = 1;
				txn_add_thing(t, prov);
			}
			free_dep_thing(&dep);
		}
	}
	return check_txn_conflicts(c, t);
}

int plan_upgrade(config *c, meow_txn *t) {
	int i;
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (!l->name) continue;
		pkg *s = find_sync_pkg(l->name);
		if (!s) continue;
		if (version_fight(s->version, l->version) <= 0) continue;
		if (is_ignored(c, s)) {
			warn("%s: ignoring package upgrade (%s => %s)", s->name, l->version, s->version);
			continue;
		}
		if (is_holdpkg(c, s->name)) {
			if (!ask_yes_no("%s-%s: upgrade? ", s->name, s->version)) {
				warn("%s: ignoring package upgrade (holdpkg)", s->name);
				continue;
			}
		}
		s->is_upgrade = 1;
		s->reason = l->reason;
		txn_add_thing(t, s);
	}
	if (t->nadd == 0) return 0;
	return prepare_txn_thing(c, t);
}

// is this package still needed? scan everyone's deps and find out.
int anyone_need_this(config *c, meow_txn *t, pkg *target) {
	(void)c;
	int i, j;
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (l == target) continue;
		if (in_rm(t, l->name)) continue;
		for (j = 0; j < l->depends.n; j++) {
			dep_thing dep;
			parse_dep_thing(l->depends.v[j], &dep);
			if (dep.mod && strchr(dep.name, ':')) {
				char *colon = strchr(dep.name, ':');
				*colon = '\0';
			}
			int m = meowpkg_matches_dep(target, &dep);
			free_dep_thing(&dep);
			if (m) return 1;
		}
	}
	return 0;
}

static int depends_on_rm(meow_txn *t, pkg *l) {
	int i, j;
	for (i = 0; i < t->nrm; i++) {
		for (j = 0; j < l->depends.n; j++) {
			dep_thing dep;
			parse_dep_thing(l->depends.v[j], &dep);
			if (dep.mod && strchr(dep.name, ':')) {
				char *colon = strchr(dep.name, ':');
				*colon = '\0';
			}
			int m = meowpkg_matches_dep(t->rm[i], &dep);
			free_dep_thing(&dep);
			if (m) return 1;
		}
	}
	return 0;
}

// -R, -Rs, -Rc, and friends. recursive removal is just "keep deleting until nothing is lonely".
// blah blah blah blah :3
int plan_remove(config *c, const char **targets, int ntargets, int recursive, int nosave, int cascade, int unneeded, meow_txn *t, meow_list *notfound) {
	int i;
	for (i = 0; i < ntargets; i++) {
		const char *target = targets[i];
		pkg *l = find_local_pkg(target);
		if (!l) {
			meow_list members;
			memset(&members, 0, sizeof members);
			if (local_group_members(target, &members) > 0) {
				int m;
				for (m = 0; m < members.n; m++) {
					pkg *gp = find_local_pkg(members.v[m]);
					if (gp) txn_rm_thing(t, gp);
				}
				meow_list_free(&members);
				continue;
			}				if (notfound) {
					meow_list_add(notfound, target);
					continue;
				}
				error("target not found: %s", target);
				return -1;
			}
			if (unneeded && anyone_need_this(c, t, l)) {
			warn("%s: skipping, required by other packages", l->name);
			continue;
		}
		txn_rm_thing(t, l);
	}
	if (recursive) {
		int changed = 1;
		while (changed) {
			changed = 0;
			for (i = 0; i < g_n_installed; i++) {
				pkg *l = g_installed_pkgs[i];
				if (in_rm(t, l->name)) continue;
				if (l->reason != 1) continue;
				if (!anyone_need_this(c, t, l)) {
					txn_rm_thing(t, l);
					changed = 1;
				}
			}
		}
	}
	if (cascade) {
		int changed = 1;
		while (changed) {
			changed = 0;
			for (i = 0; i < g_n_installed; i++) {
				pkg *l = g_installed_pkgs[i];
				if (in_rm(t, l->name)) continue;
				if (depends_on_rm(t, l)) {
					txn_rm_thing(t, l);
					changed = 1;
				}
			}
		}
	}
	for (i = 0; i < g_n_installed; i++) {
		pkg *l = g_installed_pkgs[i];
		if (in_rm(t, l->name)) continue;
		if (depends_on_rm(t, l)) {
			error("failed to prepare transaction (could not satisfy dependencies)");
			error("removing %s breaks dependency required by %s", t->rm[0]->name, l->name);
			return -1;
		}
	}
	t->recursive = recursive;
	t->nosave = nosave;
	t->cascade = cascade;
	t->unneeded = unneeded;
	return 0;
}
