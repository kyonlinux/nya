// db.c — the local + sync databases. this is where -Q gets its knowledge,
// and where pacman compatibility is won or lost. no pressure.

#include "nya.h"

pkg **g_repo_pkgs = NULL;
int g_n_repo_pkgs = 0;
pkg **g_installed_pkgs = NULL;
int g_n_installed = 0;
meow_map *g_file_owner = NULL;
static meow_map *g_file_owner_multi = NULL;

static void add_local_owners(pkg *p);
static void del_local_index(pkg *p);

static void add_multi_owner(const char *f, const char *name) {
	if (!g_file_owner_multi) g_file_owner_multi = new_meow_map(1 << 15);
	meow_list *l = meow_map_get(g_file_owner_multi, f);
	if (!l) {
		l = gimme_zeroed_mem(1, sizeof *l);
		meow_map_put(g_file_owner_multi, f, l);
	}
	if (!meow_list_has(l, name)) meow_list_add(l, name);
}

int file_has_other_owner(const char *relpath, const char *pkgname) {
	if (!g_file_owner_multi) return 0;
	meow_list *l = meow_map_get(g_file_owner_multi, relpath);
	if (!l) return 0;
	int i;
	for (i = 0; i < l->n; i++) {
		if (strcmp(l->v[i], pkgname) != 0) return 1;
	}
	return 0;
}

void free_owner_map(void) {
	if (g_file_owner_multi) {
		int i;
		for (i = 0; i < g_file_owner_multi->n; i++) {
			meow_map_node *node = g_file_owner_multi->buckets[i];
			while (node) {
				meow_list_free((meow_list *)node->v);
				free(node->v);
				node = node->next;
			}
		}
		meow_map_free(g_file_owner_multi);
		g_file_owner_multi = NULL;
	}
	if (g_file_owner) {
		meow_map_free(g_file_owner);
		g_file_owner = NULL;
	}
}

static void add_db_strings(meow_list *s, const char *val) {
	meow_list tmp;
	memset(&tmp, 0, sizeof tmp);
	meow_list_split_ws(val, &tmp);
	int i;
	for (i = 0; i < tmp.n; i++) {
		if (!meow_list_has(s, tmp.v[i])) meow_list_add(s, tmp.v[i]);
	}
	meow_list_free(&tmp);
}

pkg *new_meowpkg(const char *repo) {
	pkg *p = gimme_zeroed_mem(1, sizeof *p);
	p->repo = repo ? dupe_string(repo) : NULL;
	p->reason = 0;
	return p;
}

void free_meowpkg(pkg *p) {
	if (!p) return;
	free(p->repo);
	free(p->name);
	free(p->base);
	free(p->version);
	free(p->desc);
	free(p->url);
	free(p->arch);
	free(p->packager);
	free(p->builddate);
	free(p->installdate);
	free(p->md5sum);
	free(p->sha256sum);
	free(p->pgpsig);
	free(p->validation);
	free(p->filename);
	free(p->mtree_data);
	free(p->install_data);
	meow_list_free(&p->provides);
	meow_list_free(&p->depends);
	meow_list_free(&p->optdepends);
	meow_list_free(&p->conflicts);
	meow_list_free(&p->replaces);
	meow_list_free(&p->groups);
	meow_list_free(&p->licenses);
	meow_list_free(&p->backup);
	meow_list_free(&p->owners);
	meow_list_free(&p->files);
	free(p);
}

static meow_map *g_sync_idx;
static meow_map *g_sync_name = NULL;
static meow_map *g_local_idx = NULL;
static meow_map *g_local_dir_idx = NULL;
static meow_map *g_local_prov = NULL;
static meow_map *g_sync_prov = NULL;

static void provider_name(const char *prov, char *out, size_t n) {
	size_t i = 0;
	while (prov[i] && prov[i] != '<' && prov[i] != '>' && prov[i] != '=' && i + 1 < n) {
		out[i] = prov[i];
		i++;
	}
	while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t')) i--;
	out[i] = '\0';
}

static void add_provider(meow_map *idx, const char *prov, const char *pkgname) {
	char nm[512];
	provider_name(prov, nm, sizeof nm);
	if (!nm[0]) return;
	meow_list *l = meow_map_get(idx, nm);
	if (!l) {
		l = gimme_zeroed_mem(1, sizeof *l);
		meow_map_put(idx, nm, l);
	}
	if (!meow_list_has(l, pkgname)) meow_list_add(l, pkgname);
}

static void free_provider_index(meow_map *idx) {
	if (!idx) return;
	int i;
	for (i = 0; i < idx->n; i++) {
		meow_map_node *node = idx->buckets[i];
		while (node) {
			meow_list_free((meow_list *)node->v);
			free(node->v);
			node = node->next;
		}
	}
	meow_map_free(idx);
}

void prov_key(const char *prov, char *out, size_t n) {
	provider_name(prov, out, n);
}

meow_list *local_providers(const char *name) {
	return g_local_prov ? meow_map_get(g_local_prov, name) : NULL;
}

meow_list *sync_providers(const char *name) {
	return g_sync_prov ? meow_map_get(g_sync_prov, name) : NULL;
}

static void rebuild_local_providers(void) {
	free_provider_index(g_local_prov);
	g_local_prov = new_meow_map(1 << 15);
	int i, j;
	for (i = 0; i < g_n_installed; i++) {
		pkg *p = g_installed_pkgs[i];
		if (!p->name) continue;
		for (j = 0; j < p->provides.n; j++) add_provider(g_local_prov, p->provides.v[j], p->name);
	}
}

static void rebuild_sync_providers(void) {
	free_provider_index(g_sync_prov);
	g_sync_prov = new_meow_map(1 << 15);
	int i, j;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		pkg *p = g_repo_pkgs[i];
		if (!p->name) continue;
		for (j = 0; j < p->provides.n; j++) add_provider(g_sync_prov, p->provides.v[j], p->name);
	}
}

static void add_local_index(pkg *p) {
	if (!g_local_idx || !p->name) return;
	meow_map_put(g_local_idx, p->name, p);
	if (p->name && p->version) {
		char tmp[1100];
		snprintf(tmp, sizeof tmp, "%s-%s", p->name, p->version);
		meow_map_put(g_local_dir_idx, tmp, p);
	}
}

static pkg *find_local_index(const char *name) {
	if (g_local_idx) return meow_map_get(g_local_idx, name);
	int i;
	for (i = 0; i < g_n_installed; i++) {
		if (g_installed_pkgs[i]->name && strcmp(g_installed_pkgs[i]->name, name) == 0) return g_installed_pkgs[i];
	}
	return NULL;
}

static void add_sync_index(pkg *p) {
	if (!g_sync_idx || !p->name || !p->version || !p->repo) return;
	char tmp[1100];
	snprintf(tmp, sizeof tmp, "%s/%s-%s", p->repo, p->name, p->version);
	meow_map_put(g_sync_idx, tmp, p);
}

static void add_sync_thing(pkg *p) {
	g_repo_pkgs = grow_mem(g_repo_pkgs, (g_n_repo_pkgs + 1) * sizeof(pkg *));
	g_repo_pkgs[g_n_repo_pkgs++] = p;
	add_sync_index(p);
	if (g_sync_name && p->name && !meow_map_has(g_sync_name, p->name)) meow_map_put(g_sync_name, p->name, p);
}

static pkg *add_local_thing(config *c, pkg *p, const char *dbdir) {
	if (!g_local_idx) g_local_idx = new_meow_map(1 << 12);
	if (!g_local_dir_idx) g_local_dir_idx = new_meow_map(1 << 12);
	/* local db dirs are keyed as <name>-<version>; drop stale versions of the same package */
	int dup = -1;
	int i;
	for (i = 0; i < g_n_installed; i++) {
		if (g_installed_pkgs[i]->name && p->name && strcmp(g_installed_pkgs[i]->name, p->name) == 0) {
			dup = i;
			break;
		}
	}
	if (dup >= 0) {
		if (p->version && g_installed_pkgs[dup]->version && version_fight(p->version, g_installed_pkgs[dup]->version) > 0) {
			/* newer version replaces the stale entry */
			pkg *old = g_installed_pkgs[dup];
			char olddir[4400];
			if (old->name && old->version)
				snprintf(olddir, sizeof olddir, "%s/local/%s-%s", c->dbpath, old->name, old->version);
			else olddir[0] = '\0';
			del_local_index(old);
			free_meowpkg(old);
			g_installed_pkgs[dup] = p;
			add_local_index(p);
			if (olddir[0]) yeet_path(olddir);
			return p;
		}
		/* stale version of an already known package: skip and remove the
		 * duplicate local-db directory so pacman stops warning about it */
		free_meowpkg(p);
		if (dbdir) yeet_path(dbdir);
		return g_installed_pkgs[dup];
	}
	g_installed_pkgs = grow_mem(g_installed_pkgs, (g_n_installed + 1) * sizeof(pkg *));
	g_installed_pkgs[g_n_installed++] = p;
	add_local_index(p);
	return p;
}

static void split_name_and_version(const char *dir, char *name, size_t nlen, char *ver, size_t vlen) {
	const char *dash = strrchr(dir, '-');
	if (dash) {
		size_t nl = dash - dir;
		if (nl >= nlen) nl = nlen - 1;
		memcpy(name, dir, nl);
		name[nl] = '\0';
		snprintf(ver, vlen, "%s", dash + 1);
	} else {
		snprintf(name, nlen, "%s", dir);
		snprintf(ver, vlen, "%s", "0");
	}
}

static void set_desc_string(char **dst, const char *val) {
	free(*dst);
	*dst = dupe_string(val);
}

static void desc_into_meowpkg(pkg *p, const char *data) {
	const char *p2 = data;
	char key[64];
	char val[8192];
	for (;;) {
		const char *nl = strchr(p2, '\n');
		size_t linelen = nl ? (size_t)(nl - p2) : strlen(p2);
		if (linelen >= 2 && p2[0] == '%' && p2[linelen - 1] == '%') {
			snprintf(key, sizeof key, "%.*s", (int)(linelen - 2), p2 + 1);
			p2 = nl ? nl + 1 : p2 + linelen;
			size_t vlen = 0;
			val[0] = '\0';
			while (*p2 && !(p2[0] == '%')) {
				const char *nl2 = strchr(p2, '\n');
				size_t l2 = nl2 ? (size_t)(nl2 - p2) : strlen(p2);
				if (l2 > 0 && l2 + vlen + 2 < sizeof val) {
					if (vlen > 0) val[vlen++] = '\n';
					memcpy(val + vlen, p2, l2);
					vlen += l2;
					val[vlen] = '\0';
				}
				if (!nl2) break;
				p2 = nl2 + 1;
			}
			val[vlen] = '\0';
			trim_whiskers(val);
			if (strcmp(key, "NAME") == 0) set_desc_string(&p->name, val);
			else if (strcmp(key, "BASE") == 0) set_desc_string(&p->base, val);
			else if (strcmp(key, "VERSION") == 0) set_desc_string(&p->version, val);
			else if (strcmp(key, "DESC") == 0) set_desc_string(&p->desc, val);
			else if (strcmp(key, "URL") == 0) set_desc_string(&p->url, val);
			else if (strcmp(key, "ARCH") == 0) set_desc_string(&p->arch, val);
			else if (strcmp(key, "PACKAGER") == 0) set_desc_string(&p->packager, val);
			else if (strcmp(key, "BUILDDATE") == 0) {
				set_desc_string(&p->builddate, val);
				p->builddate_ts = atoll(val);
			} else if (strcmp(key, "INSTALLDATE") == 0) {
				set_desc_string(&p->installdate, val);
				p->installdate_ts = atoll(val);
			} else if (strcmp(key, "SIZE") == 0) {
				p->isize = atoll(val);
			} else if (strcmp(key, "CSIZE") == 0) {
				p->csize = atoll(val);
			} else if (strcmp(key, "ISIZE") == 0) {
				p->isize = atoll(val);
			} else if (strcmp(key, "MD5SUM") == 0) set_desc_string(&p->md5sum, val);
			else if (strcmp(key, "SHA256SUM") == 0) set_desc_string(&p->sha256sum, val);
			else if (strcmp(key, "PGPSIG") == 0) set_desc_string(&p->pgpsig, val);
			else if (strcmp(key, "VALIDATION") == 0) set_desc_string(&p->validation, val);
			else if (strcmp(key, "FILENAME") == 0) set_desc_string(&p->filename, val);
			else if (strcmp(key, "REASON") == 0) p->reason = atoi(val);
			else if (strcmp(key, "LICENSE") == 0) add_db_strings(&p->licenses, val);
			else if (strcmp(key, "GROUPS") == 0) add_db_strings(&p->groups, val);
			else if (strcmp(key, "REPLACES") == 0) add_db_strings(&p->replaces, val);
			else if (strcmp(key, "CONFLICTS") == 0) add_db_strings(&p->conflicts, val);
			else if (strcmp(key, "PROVIDES") == 0) add_db_strings(&p->provides, val);
			else if (strcmp(key, "DEPENDS") == 0) add_db_strings(&p->depends, val);
			else if (strcmp(key, "OPTDEPENDS") == 0) add_db_strings(&p->optdepends, val);
			else if (strcmp(key, "BACKUP") == 0) add_db_strings(&p->backup, val);
		} else {
			if (!nl) break;
			p2 = nl + 1;
		}
	}
	if (!p->base) p->base = dupe_string(p->name ? p->name : "");
	if (!p->filename && p->name && p->version && p->arch) {
		char *f = gimme_mem(strlen(p->name) + strlen(p->version) + strlen(p->arch) + 32);
		sprintf(f, "%s-%s-%s.pkg.tar.zst", p->name, p->version, p->arch);
		p->filename = f;
	}
}

static void files_into_meowpkg(pkg *p, const char *data) {
	const char *p2 = data;
	int in_files = 0;
	int in_backup = 0;
	for (;;) {
		const char *nl = strchr(p2, '\n');
		size_t linelen = nl ? (size_t)(nl - p2) : strlen(p2);
		if (linelen >= 2 && p2[0] == '%' && p2[linelen - 1] == '%') {
			in_files = linelen == 7 && strncmp(p2, "%FILES%", 7) == 0;
			in_backup = linelen == 8 && strncmp(p2, "%BACKUP%", 8) == 0;
			p2 = nl ? nl + 1 : p2 + linelen;
			continue;
		}
		if (linelen > 0) {
			char *line = dupe_string_n(p2, linelen);
			if (in_files) meow_list_add(&p->files, line);
			else if (in_backup) {
				char *tab = strchr(line, '\t');
				if (tab) *tab = '\0';
				meow_list_add(&p->backup, line);
			}
			free(line);
		}
		if (!nl) break;
		p2 = nl + 1;
	}
}

#define DB_LOAD_DESC_ONLY 1
#define DB_LOAD_FILES 2
#define DB_LOAD_DEPENDS 3
#define DB_LOAD_MTREE 4

int load_sync_db_with_flags(config *c, const char *dbfile, const char *reponame, int flags);

int load_sync_db(config *c, const char *dbfile, const char *reponame) {
	return load_sync_db_with_flags(c, dbfile, reponame, 0);
}

int load_sync_db_light(config *c, const char *dbfile, const char *reponame) {
	
	return load_sync_db_with_flags(c, dbfile, reponame, DB_LOAD_DESC_ONLY);
}

int load_sync_db_with_flags(config *c, const char *dbfile, const char *reponame, int flags) {
	(void)c;
	if (!is_a_file(dbfile)) return 0;
	meow_reader *r = open_any_reader(dbfile);
	if (!r) {
		error("could not open database file %s", dbfile);
		return -1;
	}
	tar_walker t;
	tar_init(&t, r);
	tar_thing e;
	pkg *cur = NULL;
	char curdir[1024] = "";
	meow_map *dirmap = new_meow_map(1 << 14);
	while (tar_next(&t, &e) > 0) {
		const char *entry = e.name;
		if (begins_with(entry, "./")) entry += 2;
		const char *slash = strchr(entry, '/');
		if (!slash) {
			tar_skip(&t);
			continue;
		}
		char dir[1024];
		size_t dlen = slash - entry;
		if (dlen >= sizeof dir) dlen = sizeof dir - 1;
		memcpy(dir, entry, dlen);
		dir[dlen] = '\0';
		const char *fname = slash + 1;
		if (strcmp(curdir, dir) != 0) {
			snprintf(curdir, sizeof curdir, "%s", dir);
			cur = meow_map_get(dirmap, dir);
			if (!cur) {
				char name[512], ver[512];
				split_name_and_version(dir, name, sizeof name, ver, sizeof ver);
				cur = new_meowpkg(reponame);
				cur->name = dupe_string(name);
				cur->version = dupe_string(ver);
				add_sync_thing(cur);
				meow_map_put(dirmap, dir, cur);
			}
		}
		char *data = NULL;
		if (e.size > 0) {
			data = gimme_mem(e.size + 1);
			long off = 0;
			while (off < e.size) {
				long got = tar_read(&t, data + off, e.size - off);
				if (got <= 0) break;
				off += got;
			}
			data[off] = '\0';
		} else {
			tar_skip(&t);
		}
		if (data) {
			if (strcmp(fname, "desc") == 0) {
				desc_into_meowpkg(cur, data);
				if (g_sync_name && cur->name && !meow_map_has(g_sync_name, cur->name)) meow_map_put(g_sync_name, cur->name, cur);
			}
			else if (flags & DB_LOAD_FILES && strcmp(fname, "files") == 0) files_into_meowpkg(cur, data);
			else if (flags & DB_LOAD_DEPENDS && strcmp(fname, "depends") == 0) {
				meow_list tmp;
				memset(&tmp, 0, sizeof tmp);
				meow_list_split_ws(data, &tmp);
				int i;
				for (i = 0; i < tmp.n; i++) {
					if (!meow_list_has(&cur->depends, tmp.v[i])) meow_list_add(&cur->depends, tmp.v[i]);
				}
				meow_list_free(&tmp);
			} else if (flags & DB_LOAD_MTREE && strcmp(fname, "mtree") == 0) cur->has_mtree = 1;
			free(data);
		}
	}
	meow_map_free(dirmap);
	close_reader(r);
	return 0;
}

int load_local_db_light(config *c) {
	
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	g_n_installed = 0;
	if (g_local_idx) {
		meow_map_free(g_local_idx);
		g_local_idx = NULL;
	}
	if (g_local_dir_idx) {
		meow_map_free(g_local_dir_idx);
		g_local_dir_idx = NULL;
	}
	char localdir[4096];
	snprintf(localdir, sizeof localdir, "%s/local", c->dbpath);
	DIR *d = opendir(localdir);
	if (!d) {
		make_dirs_go_brrr(localdir, 0755);
		d = opendir(localdir);
		if (!d) {
			free_owner_map();
			return -1;
		}
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char entry[4096];
		snprintf(entry, sizeof entry, "%s/%s", localdir, de->d_name);
		if (!is_a_folder(entry)) continue;
		pkg *p = new_meowpkg("local");
		p->is_local = 1;
		char path[4600];
		snprintf(path, sizeof path, "%s/desc", entry);
		char *data = slurp_file(path, NULL);
		if (!data) {
			free_meowpkg(p);
			closedir(d);
			free_owner_map();
			return -1;
		}
		desc_into_meowpkg(p, data);
		free(data);
		snprintf(path, sizeof path, "%s/nya-host", entry);
		if (is_a_file(path)) p->is_host = 1;
		snprintf(path, sizeof path, "%s/nya-url", entry);
		if (is_a_file(path)) p->is_url = 1;
		
		if (!p->name) {
			char name[512], ver[512];
			split_name_and_version(de->d_name, name, sizeof name, ver, sizeof ver);
			p->name = dupe_string(name);
			if (!p->version) p->version = dupe_string(ver);
		}
		pkg *kept = add_local_thing(c, p, entry);
		if (kept->name && kept->version) add_local_owners(kept);
	}
	closedir(d);
	build_owner_map();
	return 0;
}

int load_local_pkg_files(config *c, pkg *p) {
	
	if (p->files_loaded) return 0;
	char entry[4096];
	char *localdir_path = NULL;
	if (p->name && p->version && *p->name && *p->version) {
		snprintf(entry, sizeof entry, "%s/local/%s-%s", c->dbpath, p->name, p->version);
		if (is_a_folder(entry)) localdir_path = dupe_string(entry);
	}
	if (!localdir_path) {
		
		char search[4096];
		snprintf(search, sizeof search, "%s/local", c->dbpath);
		DIR *d = opendir(search);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d)) != NULL) {
				if (de->d_name[0] == '.') continue;
				if (strncmp(de->d_name, p->name, strlen(p->name)) == 0) {
					snprintf(entry, sizeof entry, "%s/%s", search, de->d_name);
					if (is_a_folder(entry)) {
						localdir_path = dupe_string(entry);
						break;
					}
				}
			}
			closedir(d);
		}
	}
	if (!localdir_path) return -1;
	
	char path[4600];
	snprintf(path, sizeof path, "%s/files", localdir_path);
	char *data = slurp_file(path, NULL);
	if (data) {
		files_into_meowpkg(p, data);
		p->files_loaded = 1;
		free(data);
	}
	snprintf(path, sizeof path, "%s/mtree", localdir_path);
	if (is_a_file(path)) {
		p->has_mtree = 1;
		snprintf(p->mtree_path, sizeof p->mtree_path, "%s", path);
	}
	snprintf(path, sizeof path, "%s/install", localdir_path);
	if (is_a_file(path)) {
		long ilen = 0;
		data = slurp_file(path, &ilen);
		if (data) {
			p->install_data = data;
			p->install_len = ilen;
			p->install_loaded = 1;
		}
	}
	free(localdir_path);
	return 0;
}

int load_local_db(config *c) {
	free(g_installed_pkgs);
	g_installed_pkgs = NULL;
	g_n_installed = 0;
	if (g_local_idx) {
		meow_map_free(g_local_idx);
		g_local_idx = NULL;
	}
	if (g_local_dir_idx) {
		meow_map_free(g_local_dir_idx);
		g_local_dir_idx = NULL;
	}
	char localdir[4096];
	snprintf(localdir, sizeof localdir, "%s/local", c->dbpath);
	DIR *d = opendir(localdir);
	if (!d) {
		make_dirs_go_brrr(localdir, 0755);
		d = opendir(localdir);
		if (!d) {
			free_owner_map();
			return -1;
		}
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char entry[4096];
		snprintf(entry, sizeof entry, "%s/%s", localdir, de->d_name);
		if (!is_a_folder(entry)) continue;
		pkg *p = new_meowpkg("local");
		p->is_local = 1;
		char path[4600];
		snprintf(path, sizeof path, "%s/desc", entry);
		char *data = slurp_file(path, NULL);
		if (!data) {
			free_meowpkg(p);
			closedir(d);
			free_owner_map();
			return -1;
		}
		desc_into_meowpkg(p, data);
		free(data);
		snprintf(path, sizeof path, "%s/nya-host", entry);
		if (is_a_file(path)) p->is_host = 1;
		snprintf(path, sizeof path, "%s/nya-url", entry);
		if (is_a_file(path)) p->is_url = 1;
		snprintf(path, sizeof path, "%s/files", entry);
		data = slurp_file(path, NULL);
		if (data) {
			files_into_meowpkg(p, data);
			free(data);
		}
		snprintf(path, sizeof path, "%s/mtree", entry);
		if (is_a_file(path)) {
			p->has_mtree = 1;
			snprintf(p->mtree_path, sizeof p->mtree_path, "%s", path);
		}
		snprintf(path, sizeof path, "%s/install", entry);
		if (is_a_file(path)) {
			long ilen = 0;
			data = slurp_file(path, &ilen);
			if (data) {
				p->install_data = data;
				p->install_len = ilen;
			}
		}
		if (!p->name) {
			char name[512], ver[512];
			split_name_and_version(de->d_name, name, sizeof name, ver, sizeof ver);
			p->name = dupe_string(name);
			if (!p->version) p->version = dupe_string(ver);
		}
		pkg *kept = add_local_thing(c, p, entry);
		unload_mtree_thing(kept);
		if (kept->name && kept->version) add_local_owners(kept);
	}
	closedir(d);
	build_owner_map();
	rebuild_local_providers();
	return 0;
}

int load_mtree_thing(pkg *p) {
	if (p->mtree_data) return 0;
	if (!p->mtree_path[0]) return -1;
	long mlen = 0;
	char *data = slurp_file(p->mtree_path, &mlen);
	if (!data) return -1;
	p->mtree_data = data;
	p->mtree_len = mlen;
	return 0;
}

void unload_mtree_thing(pkg *p) {
	if (!p->mtree_data) return;
	free(p->mtree_data);
	p->mtree_data = NULL;
	p->mtree_len = 0;
}

int load_all_sync_dbs(config *c) {
	
	int i;
	if (g_sync_idx) meow_map_free(g_sync_idx);
	g_sync_idx = new_meow_map(1 << 17);
	if (g_sync_name) meow_map_free(g_sync_name);
	g_sync_name = new_meow_map(1 << 17);
	for (i = 0; i < g_n_repo_pkgs; i++) add_sync_index(g_repo_pkgs[i]);
	for (i = 0; i < c->nrepos; i++) {
		char dbfile[4096];
		snprintf(dbfile, sizeof dbfile, "%s/sync/%s.db", c->dbpath, c->repos[i]->name);
		if (is_a_file(dbfile)) {
			load_sync_db(c, dbfile, c->repos[i]->name);
		} else if (c->nrepos > 0) {
			warn("no database file for repository '%s' (use 'nya update')", c->repos[i]->name);
		}
	}
	g_installed_pkgs = NULL;
	g_n_installed = 0;
	rebuild_sync_providers();
	return 0;
}

int load_everything_light(config *c) {
	
	int i;
	if (g_sync_idx) meow_map_free(g_sync_idx);
	g_sync_idx = new_meow_map(1 << 17);
	if (g_sync_name) meow_map_free(g_sync_name);
	g_sync_name = new_meow_map(1 << 17);
	for (i = 0; i < g_n_repo_pkgs; i++) add_sync_index(g_repo_pkgs[i]);
	for (i = 0; i < c->nrepos; i++) {
		char dbfile[4096];
		snprintf(dbfile, sizeof dbfile, "%s/sync/%s.db", c->dbpath, c->repos[i]->name);
		if (is_a_file(dbfile)) {
			load_sync_db(c, dbfile, c->repos[i]->name);
		} else if (c->nrepos > 0) {
			warn("no database file for repository '%s' (use 'nya update')", c->repos[i]->name);
		}
	}
	load_local_db_light(c);
	rebuild_sync_providers();
	return 0;
}

int load_everything(config *c) {
	int i;
	if (g_sync_idx) meow_map_free(g_sync_idx);
	g_sync_idx = new_meow_map(1 << 17);
	if (g_sync_name) meow_map_free(g_sync_name);
	g_sync_name = new_meow_map(1 << 17);
	for (i = 0; i < g_n_repo_pkgs; i++) add_sync_index(g_repo_pkgs[i]);
	for (i = 0; i < c->nrepos; i++) {
		char dbfile[4096];
		snprintf(dbfile, sizeof dbfile, "%s/sync/%s.db", c->dbpath, c->repos[i]->name);
		if (is_a_file(dbfile)) {
			load_sync_db(c, dbfile, c->repos[i]->name);
		} else if (c->nrepos > 0) {
			warn("no database file for repository '%s' (use 'nya update')", c->repos[i]->name);
		}
	}
	load_local_db(c);
	rebuild_sync_providers();
	return 0;
}

pkg *find_sync_pkg(const char *name) {
	if (g_sync_name) return meow_map_get(g_sync_name, name);
	int i;
	for (i = 0; i < g_n_repo_pkgs; i++) {
		if (g_repo_pkgs[i]->name && strcmp(g_repo_pkgs[i]->name, name) == 0) return g_repo_pkgs[i];
	}
	return NULL;
}

pkg *find_sync_pkg_exact(const char *repo, const char *name) {
	int i;
	if (repo) {
		for (i = 0; i < g_n_repo_pkgs; i++) {
			if (g_repo_pkgs[i]->name && strcmp(g_repo_pkgs[i]->name, name) == 0 &&
			    strcmp(g_repo_pkgs[i]->repo, repo) == 0)
				return g_repo_pkgs[i];
		}
		return NULL;
	}
	return find_sync_pkg(name);
}

pkg *find_local_pkg(const char *name) {
	return find_local_index(name);
}

void build_owner_map(void) {
	free_owner_map();
	g_file_owner = new_meow_map(1 << 20);
	g_file_owner_multi = new_meow_map(1 << 17);
	int i, j;
	for (i = 0; i < g_n_installed; i++) {
		pkg *p = g_installed_pkgs[i];
		if (!p->name) continue;
		for (j = 0; j < p->files.n; j++) {
			const char *f = p->files.v[j];
			size_t fl = strlen(f);
			if (fl == 0) continue;
			if (f[fl - 1] != '/') {
				const char *prev = meow_map_get(g_file_owner, f);
				if (!prev) {
					meow_map_put(g_file_owner, f, p->name);
				} else if (strcmp(prev, p->name) != 0) {
					/* Shared regular file: removal must not delete it
					 * while another package still owns it. */
					add_multi_owner(f, prev);
					add_multi_owner(f, p->name);
				}
			} else {
				/* Directories are always potentially shared. */
				add_multi_owner(f, p->name);
			}
		}
	}
}

const char *owner_of_file(const char *relpath) {
	if (!g_file_owner) return NULL;
	return meow_map_get(g_file_owner, relpath);
}

static void add_local_owners(pkg *p) {
	int j;
	for (j = 0; j < p->files.n; j++) {
		const char *f = p->files.v[j];
		size_t fl = strlen(f);
		if (fl == 0 || f[fl - 1] != '/') continue;
		add_multi_owner(f, p->name);
	}
}

static void del_multi_owner(meow_list *l, const char *name) {
	int j, w = 0;
	for (j = 0; j < l->n; j++) {
		if (strcmp(l->v[j], name) == 0) {
			free(l->v[j]);
			continue;
		}
		l->v[w++] = l->v[j];
	}
	l->n = w;
}

void remove_local_owner(const char *relpath, const char *pkgname) {
	meow_list *l = g_file_owner_multi ? meow_map_get(g_file_owner_multi, relpath) : NULL;
	if (!l) return;
	del_multi_owner(l, pkgname);
	if (l->n == 0) {
		int j;
		for (j = 0; j < l->n; j++) free(l->v[j]);
		free(l->v);
		free(l);
		meow_map_del(g_file_owner_multi, relpath);
	}
	if (g_file_owner) {
		const char *cur = meow_map_get(g_file_owner, relpath);
		if (cur && strcmp(cur, pkgname) == 0) {
			meow_list *l2 = g_file_owner_multi ? meow_map_get(g_file_owner_multi, relpath) : NULL;
			if (l2 && l2->n > 0) meow_map_put(g_file_owner, relpath, l2->v[0]);
			else meow_map_del(g_file_owner, relpath);
		}
	}
}

static void del_local_index(pkg *p) {
	if (g_local_idx && p->name) meow_map_del(g_local_idx, p->name);
	if (g_local_dir_idx && p->name && p->version) {
		char tmp[1100];
		snprintf(tmp, sizeof tmp, "%s-%s", p->name, p->version);
		meow_map_del(g_local_dir_idx, tmp);
	}
}

static void forget_local_pkg(pkg *p) {
	if (!p) return;
	del_local_index(p);
	int i;
	for (i = 0; i < p->nowners; i++) remove_local_owner(p->owners.v[i], p->name);
	meow_list_free(&p->owners);
	p->nowners = 0;
}

int local_pkg_path(config *c, pkg *p, char *out, size_t n) {
	snprintf(out, n, "%s/local/%s-%s", c->dbpath, p->name, p->version);
	return 0;
}

static void fwrite_section(FILE *f, const char *key, const char *value) {
	fprintf(f, "%%%s%%\n%s\n\n", key, value);
}

static void fwrite_list(FILE *f, const char *key, meow_list *s) {
	if (s->n == 0) return;
	fprintf(f, "%%%s%%\n", key);
	int i;
	for (i = 0; i < s->n; i++) fprintf(f, "%s\n", s->v[i]);
	fprintf(f, "\n");
}

int write_local_pkg(config *c, pkg *p) {
	char dir[4096];
	local_pkg_path(c, p, dir, sizeof dir);
	if (make_dirs_go_brrr(dir, 0755) != 0) {
		error("could not create directory %s", dir);
		return -1;
	}
	char tmp[4600], final[4600];
	snprintf(tmp, sizeof tmp, "%s/desc.nya-tmp", dir);
	snprintf(final, sizeof final, "%s/desc", dir);
	FILE *f = fopen(tmp, "w");
	if (!f) return -1;
	char sizebuf[64];
	snprintf(sizebuf, sizeof sizebuf, "%lld", p->isize);
	fwrite_section(f, "NAME", p->name ? p->name : "");
	if (p->base && *p->base) fwrite_section(f, "BASE", p->base);
	fwrite_section(f, "VERSION", p->version ? p->version : "");
	if (p->desc && *p->desc) fwrite_section(f, "DESC", p->desc);
	if (p->url && *p->url) fwrite_section(f, "URL", p->url);
	if (p->arch && *p->arch) fwrite_section(f, "ARCH", p->arch);
	if (p->builddate && *p->builddate) fwrite_section(f, "BUILDDATE", p->builddate);
	char idate[64];
	snprintf(idate, sizeof idate, "%lld", (long long)time(NULL));
	fwrite_section(f, "INSTALLDATE", idate);
	if (p->packager && *p->packager) fwrite_section(f, "PACKAGER", p->packager);
	fwrite_section(f, "SIZE", sizebuf);
	char reason[8];
	snprintf(reason, sizeof reason, "%d", p->reason);
	fwrite_section(f, "REASON", reason);
	fwrite_section(f, "VALIDATION", p->validation && *p->validation ? p->validation : "none");
	fwrite_list(f, "LICENSE", &p->licenses);
	fwrite_list(f, "GROUPS", &p->groups);
	fwrite_list(f, "REPLACES", &p->replaces);
	fwrite_list(f, "CONFLICTS", &p->conflicts);
	fwrite_list(f, "PROVIDES", &p->provides);
	fwrite_list(f, "DEPENDS", &p->depends);
	fwrite_list(f, "OPTDEPENDS", &p->optdepends);
	fclose(f);
	rename(tmp, final);
	snprintf(tmp, sizeof tmp, "%s/files.nya-tmp", dir);
	snprintf(final, sizeof final, "%s/files", dir);
	f = fopen(tmp, "w");
	if (!f) return -1;
	fprintf(f, "%%FILES%%\n");
	int i;
	for (i = 0; i < p->files.n; i++) fprintf(f, "%s\n", p->files.v[i]);
	fprintf(f, "\n");
	if (p->backup.n) {
		fprintf(f, "%%BACKUP%%\n");
		for (i = 0; i < p->backup.n; i++) fprintf(f, "%s\t(null)\n", p->backup.v[i]);
		fprintf(f, "\n");
	}
	fclose(f);
	rename(tmp, final);
	if (p->mtree_data && p->mtree_len > 0) {
		snprintf(tmp, sizeof tmp, "%s/mtree.nya-tmp", dir);
		snprintf(final, sizeof final, "%s/mtree", dir);
		spit_file(tmp, p->mtree_data, p->mtree_len, 0644);
		rename(tmp, final);
	}
	if (p->install_data && p->install_len > 0) {
		snprintf(tmp, sizeof tmp, "%s/install.nya-tmp", dir);
		snprintf(final, sizeof final, "%s/install", dir);
		spit_file(tmp, p->install_data, p->install_len, 0644);
		rename(tmp, final);
	}
	snprintf(tmp, sizeof tmp, "%s/nya-url", dir);
	if (p->is_url) {
		spit_file(tmp, "installed from a package file or URL\n", 37, 0644);
	} else {
		unlink(tmp);
	}
	return 0;
}

void remove_local_pkg(config *c, const char *name, const char *version) {
	pkg *p = find_local_index(name);
	if (p && p->version && strcmp(p->version, version) == 0) forget_local_pkg(p);
	char dir[4096];
	snprintf(dir, sizeof dir, "%s/local/%s-%s", c->dbpath, name, version);
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
			char p[4600];
			snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
			unlink(p);
		}
		closedir(d);
		rmdir(dir);
	}
}

int check_db_corruption(config *c) {
	char localdir[4096];
	snprintf(localdir, sizeof localdir, "%s/local", c->dbpath);
	DIR *d = opendir(localdir);
	if (!d) return 0;
	int issues = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		if (strcmp(de->d_name, "ALPM_DB_VERSION") == 0 || strcmp(de->d_name, "files") == 0) continue;
		char entry[4600];
		snprintf(entry, sizeof entry, "%s/%s", localdir, de->d_name);
		if (!is_a_folder(entry)) {
			error("corrupted db entry: %s is not a directory", de->d_name);
			issues++;
			continue;
		}
		char name[512], ver[512];
		split_name_and_version(de->d_name, name, sizeof name, ver, sizeof ver);
		if (!*name) {
			error("invalid name for database entry '%s'", de->d_name);
			issues++;
			continue;
		}
		char descpath[4600];
		snprintf(descpath, sizeof descpath, "%s/desc", entry);
		if (!is_a_file(descpath)) {
			error("could not open file %s (missing desc)", descpath);
			issues++;
		}
	}
	closedir(d);
	if (issues > 0) {
		error("%d corrupted database entries found - run 'sudo nya clean --all' or manually fix /var/lib/pacman/local/", issues);
	}
	return issues;
}

meow_map *hashy_mtree_map(const char *data, long len) {
	meow_map *m = new_meow_map(256);
	const char *p = data;
	const char *end = data + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', end - p);
		size_t l = nl ? (size_t)(nl - p) : (size_t)(end - p);
		char *line = dupe_string_n(p, l);
		char *t = trim_whiskers(line);
		if (*t && *t != '#' && !begins_with(t, "/set") && !begins_with(t, "/unset")) {
			char *sp = strchr(t, ' ');
			if (!sp) sp = strchr(t, '\t');
			if (sp) {
				*sp = '\0';
				char *path = trim_whiskers(t);
				if (begins_with(path, "./")) path += 2;
				const char *rest = sp + 1;
				const char *sha = NULL;
				const char *q = rest;
				while ((q = strstr(q, "sha256digest=")) != NULL) {
					q += strlen("sha256digest=");
					const char *e = q;
					while (*e && *e != ' ' && *e != '\t' && *e != '\n') e++;
					if (e - q == 64) {
						sha = q;
						break;
					}
				}
				if (sha) {
					char hex[65];
					memcpy(hex, sha, 64);
					hex[64] = '\0';
					if (!meow_map_has(m, path)) meow_map_put(m, path, dupe_string(hex));
				}
			}
		}
		free(line);
		p = nl ? nl + 1 : end;
	}
	return m;
}
