// world.c — /nya/world remembers what you asked for, so --remove-unneeded
// knows what to yeet and what to keep. the cat's memory.

#include "nya.h"

#define WORLD_DIR "/nya/world"

static const char *world_dir_for(config *c) {
	static char buf[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") == 0) {
		return WORLD_DIR;
	}
	snprintf(buf, sizeof buf, "%s/nya/world", c ? c->rootdir : "/");
	return buf;
}

int save_world_stuff(config *c) {
	const char *world_dir = world_dir_for(c);

	make_dirs_go_brrr(world_dir, 0755);

	char path[4096];
	snprintf(path, sizeof path, "%s/packages", world_dir);
	FILE *f = fopen(path, "w");
	if (!f) {
		error("could not write to %s", path);
		return 1;
	}

	int i;
	for (i = 0; i < g_n_installed; i++) {
		pkg *p = g_installed_pkgs[i];
		if (!p->name) continue;
		fprintf(f, "%s", p->name);
		if (p->reason == 1) fprintf(f, " (dep)");
		fprintf(f, "\n");
	}
	fclose(f);
	msg("saved %d installed packages to %s/packages", g_n_installed, world_dir);

	snprintf(path, sizeof path, "%s/depends", world_dir);
	f = fopen(path, "w");
	if (!f) {
		error("could not write to %s", path);
		return 1;
	}

	for (i = 0; i < g_n_installed; i++) {
		pkg *p = g_installed_pkgs[i];
		if (!p->name) continue;
		int j;
		for (j = 0; j < p->depends.n; j++) {
			fprintf(f, "%s: %s\n", p->name, p->depends.v[j]);
		}
	}
	fclose(f);
	msg("saved dependency info to %s/depends", world_dir);

	return 0;
}

static int is_in_world(config *c, const char *name) {
	const char *wd = world_dir_for(c);
	char path[4096];
	snprintf(path, sizeof path, "%s/packages", wd);
	FILE *f = fopen(path, "r");
	if (!f) return 0;

	char line[4096];
	int found = 0;
	while (fgets(line, sizeof line, f)) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *space = strchr(line, ' ');
		if (space) *space = '\0';
		if (strcmp(line, name) == 0) {
			found = 1;
			break;
		}
	}
	fclose(f);
	return found;
}

static meow_list *load_world_dep_things(config *c) {
	const char *wd = world_dir_for(c);
	char path[4096];
	snprintf(path, sizeof path, "%s/depends", wd);
	FILE *f = fopen(path, "r");
	if (!f) return NULL;

	meow_list *deps = gimme_zeroed_mem(1, sizeof *deps);
	char line[4096];
	while (fgets(line, sizeof line, f)) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *colon = strchr(line, ':');
		if (colon) {
			*colon = '\0';
			char *depname = colon + 1;
			while (*depname == ' ') depname++;
			if (*depname && !meow_list_has(deps, depname)) {
				meow_list_add(deps, depname);
			}
		}
	}
	fclose(f);
	return deps;
}

// remember what got installed so --remove-unneeded doesn't yeet something you wanted.
void world_add_things(config *c, meow_txn *t) {
	if (!t || t->nadd == 0) return;
	const char *wd = world_dir_for(c);
	make_dirs_go_brrr(wd, 0755);

	char path[4096];
	snprintf(path, sizeof path, "%s/packages", wd);
	FILE *pkgsf = fopen(path, "a");
	if (!pkgsf) return;

	snprintf(path, sizeof path, "%s/depends", wd);
	FILE *depf = fopen(path, "a");
	if (!depf) { fclose(pkgsf); return; }

	int i;
	for (i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (!p->name) continue;	if (is_in_world(c, p->name)) continue;
	fprintf(pkgsf, "%s\n", p->name);
	int j;
	for (j = 0; j < p->depends.n; j++) {
		fprintf(depf, "%s: %s\n", p->name, p->depends.v[j]);
	}
	}
	fclose(pkgsf);
	fclose(depf);
}

// rewrite world files after removal. NOTE: the depends rewrite is a little cursed (fix me).
void world_remove_things(config *c, meow_txn *t) {
	if (!t || t->nrm == 0) return;
	const char *wd = world_dir_for(c);
	char path[4096];

	snprintf(path, sizeof path, "%s/packages", wd);
	FILE *f = fopen(path, "r");
	if (f) {
		char tmp[4300];
		snprintf(tmp, sizeof tmp, "%s.tmp", path);
		FILE *o = fopen(tmp, "w");
		if (o) {
			char line[4096];
			while (fgets(line, sizeof line, f)) {
				char *nl = strchr(line, '\n');
				if (nl) *nl = '\0';
				int keep = 1;
				int i;
				for (i = 0; i < t->nrm; i++) {
					if (t->rm[i]->name && strcmp(line, t->rm[i]->name) == 0) {
						keep = 0;
						break;
					}
				}
				if (keep) fprintf(o, "%s\n", line);
			}
			fclose(o);
			fclose(f);
			rename(tmp, path);
		} else {
			fclose(f);
		}
	}

	snprintf(path, sizeof path, "%s/depends", wd);
	f = fopen(path, "r");
	if (f) {
		char tmp[4300];
		snprintf(tmp, sizeof tmp, "%s.tmp", path);
		FILE *o = fopen(tmp, "w");
		if (o) {
			char line[4096];
			while (fgets(line, sizeof line, f)) {
				char *nl = strchr(line, '\n');
				if (nl) *nl = '\0';
				char *colon = strchr(line, ':');
				if (colon) *colon = '\0';
				int keep = 1;
				int i;
				for (i = 0; i < t->nrm; i++) {
					if (t->rm[i]->name && strcmp(line, t->rm[i]->name) == 0) {
						keep = 0;
						break;
					}
				}
				if (keep) fprintf(o, "%s: %s\n", line, colon ? nl + 1 : "");
			}
			fclose(o);
			fclose(f);
			rename(tmp, path);
		} else {
			fclose(f);
		}
	}
}

// find packages nobody asked for and nothing needs. then ask before yeeting.
int yeet_unneeded_stuff(config *c) {
	const char *world_dir = world_dir_for(c);
	if (!is_a_folder(world_dir)) {
		error("world directory %s does not exist - run 'nya --readpkg' first", world_dir);
		return 1;
	}

	meow_list *world_deps = load_world_dep_things(c);
	if (!world_deps) {
		warn("could not load world dependencies");
	}

	meow_txn t;
	start_txn_thing(&t, c);

	int i;
	int count = 0;
	for (i = 0; i < g_n_installed; i++) {
		pkg *p = g_installed_pkgs[i];
		if (!p->name) continue;
		if (p->is_host) continue;

		if (is_in_world(c, p->name)) continue;

		int needed = 0;
		if (world_deps) {
			int j;
			for (j = 0; j < world_deps->n; j++) {
				dep_thing ds;
				if (parse_dep_thing(world_deps->v[j], &ds) == 0) {
					if (meowpkg_matches_dep(p, &ds)) {
						needed = 1;
					}
					free_dep_thing(&ds);
					if (needed) break;
				}
			}
		}

		if (!needed && !anyone_need_this(c, &t, p)) {
			txn_rm_thing(&t, p);
			count++;
		}
	}

	if (world_deps) meow_list_free(world_deps);

	if (count == 0) {
		msg("no unneeded packages found");
		free_txn_thing(&t);
		return 0;
	}

	msg("found %d unneeded package(s):", count);
	for (i = 0; i < t.nrm; i++) {
		printf("  - %s", t.rm[i]->name);
		if (t.rm[i]->reason == 1) printf(" (was auto-installed as dep)");
		printf("\n");
	}

	if (!ask_yes_no("remove these unneeded packages? ")) {
		msg("operation cancelled >.<");
		free_txn_thing(&t);
		return 1;
	}

	t.unneeded = 1;
	return send_it(c, &t, 2);
}
