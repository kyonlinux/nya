// dec/declarative.c — lua configs, decconfigs, services, and the safe system
// config migration scanner. only compiled when nya is built with VARIANT=dec. :3

#include "nya.h"
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <pwd.h>
#include <glob.h>

static char *lowercase_dupe(const char *s) {
	char *out = dupe_string(s ? s : "");
	lowercase_meow(out);
	return out;
}

static const char *declarative_config_path(config *c) {
	static char buf[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") == 0) return "/nya/config.lua";
	snprintf(buf, sizeof buf, "%s/nya/config.lua", c ? c->rootdir : "/");
	return buf;
}

static const char *declarative_config_legacy_path(config *c) {
	static char buf[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") == 0) return "/nya/config.nya";
	snprintf(buf, sizeof buf, "%s/nya/config.nya", c ? c->rootdir : "/");
	return buf;
}

static const char *declarative_world_dir(config *c) {
	static char buf[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") == 0) return "/nya/world";
	snprintf(buf, sizeof buf, "%s/nya/world", c ? c->rootdir : "/");
	return buf;
}

static int is_decl_pkg_key(const char *key) {
	char *l = lowercase_dupe(key);
	int ok = (strcmp(l, "packages") == 0 || strcmp(l, "pkgs") == 0 ||
	          strcmp(l, "systempackages") == 0 || strcmp(l, "world") == 0 ||
	          strcmp(l, "installed") == 0 || strcmp(l, "units") == 0);
	free(l);
	return ok;
}

static int is_decl_keyword(const char *tok) {
	char *l = lowercase_dupe(tok);
	int ok = (strcmp(l, "packages") == 0 || strcmp(l, "pkgs") == 0 ||
	          strcmp(l, "systempackages") == 0 || strcmp(l, "options") == 0 ||
	          strcmp(l, "true") == 0 || strcmp(l, "false") == 0 ||
	          strcmp(l, "yes") == 0 || strcmp(l, "no") == 0 ||
	          strcmp(l, "on") == 0 || strcmp(l, "off") == 0);
	free(l);
	return ok;
}

static void parse_decl_tokens(const char *text, meow_list *desired) {
	const char *p = text;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ',' || *p == '[' ||
		              *p == ']' || *p == ';' || *p == '{' || *p == '}'))
			p++;
		if (!*p) break;
		const char *start = p;
		while (*p && !isspace((unsigned char)*p) && *p != ',' && *p != '[' &&
		       *p != ']' && *p != ';' && *p != '{' && *p != '}')
			p++;
		char tok[512];
		size_t l = (size_t)(p - start);
		if (l >= sizeof tok) l = sizeof tok - 1;
		memcpy(tok, start, l);
		tok[l] = '\0';
		char *s = trim_whiskers(tok);
		/* strip leading list markers */
		while (*s == '-' || *s == '*' || *s == '+') {
			s++;
			while (*s == ' ') s++;
		}
		if (*s == '\0') continue;
		/* strip version comparators */
		char *comp = strpbrk(s, "=<>");
		if (comp && comp > s) *comp = '\0';
		char *t = trim_whiskers(s);
		if (!*t || is_decl_keyword(t)) continue;
		if (!meow_list_has(desired, t)) meow_list_add(desired, t);
	}
}

/* lua helpers ------------------------------------------------------------- */

static int lua_stack_index(lua_State *L, int idx) {
	return idx < 0 ? lua_gettop(L) + idx + 1 : idx;
}

static void lua_add_string_values(lua_State *L, int idx, meow_list *out) {
	idx = lua_stack_index(L, idx);
	if (lua_isstring(L, idx)) {
		const char *s = lua_tostring(L, idx);
		if (s && *s && !meow_list_has(out, s)) meow_list_add(out, s);
		return;
	}
	if (!lua_istable(L, idx)) return;
	lua_pushnil(L);
	while (lua_next(L, idx) != 0) {
		if (lua_isstring(L, -1)) {
			const char *s = lua_tostring(L, -1);
			if (s && *s && !meow_list_has(out, s)) meow_list_add(out, s);
		}
		lua_pop(L, 1);
	}
}

static int lua_add_package_fields(lua_State *L, int idx, meow_list *out) {
	static const char *keys[] = {
		"packages", "pkgs", "systempackages", "world", "installed", NULL
	};
	int found = 0;
	int i;
	idx = lua_stack_index(L, idx);
	for (i = 0; keys[i]; i++) {
		lua_getfield(L, idx, keys[i]);
		if (lua_isstring(L, -1) || lua_istable(L, -1)) {
			lua_add_string_values(L, -1, out);
			found = 1;
		}
		lua_pop(L, 1);
	}
	return found;
}

static lua_State *open_lua_config(const char *path) {
	lua_State *L = luaL_newstate();
	if (!L) {
		error("lua: could not create a state for %s", path);
		return NULL;
	}
	luaL_openlibs(L);
	int rc = luaL_loadfile(L, path);
	if (rc == 0) rc = lua_pcall(L, 0, 1, 0);
	if (rc != 0) {
		const char *err = lua_tostring(L, -1);
		error("lua config %s: %s", path, err ? err : "unknown lua error");
		lua_close(L);
		return NULL;
	}
	return L;
}

static int parse_lua_declarative_config(config *c, const char *path, meow_list *desired) {
	(void)c;
	lua_State *L = open_lua_config(path);
	if (!L) return -1;
	int found = 0;
	if (lua_istable(L, -1)) {
		int idx = lua_stack_index(L, -1);
		found = lua_add_package_fields(L, idx, desired);
		if (!found) {
			lua_add_string_values(L, idx, desired);
			found = desired->n > 0;
		}
	}
	if (!found) {
		lua_getglobal(L, "config");
		if (lua_istable(L, -1)) {
			int idx = lua_stack_index(L, -1);
			found = lua_add_package_fields(L, idx, desired);
			if (!found) {
				lua_add_string_values(L, idx, desired);
				found = desired->n > 0;
			}
		}
		lua_pop(L, 1);
	}
	if (!found) {
		lua_getglobal(L, "packages");
		lua_add_string_values(L, -1, desired);
		lua_pop(L, 1);
	}
	lua_close(L);
	return 0;
}

static int parse_legacy_declarative_config(const char *path, meow_list *desired) {
	FILE *f = fopen(path, "r");
	if (!f) {
		error("could not open declarative config %s", path);
		return -1;
	}
	char line[8192];
	int in_pkgs = 0;
	while (fgets(line, sizeof line, f)) {
		char *hash = strchr(line, '#');
		/* keep # inside urls */
		if (hash && (hash == line || (hash > line && isspace((unsigned char)hash[-1])))) *hash = '\0';
		char *s = trim_whiskers(line);
		if (*s == '\0') continue;
		if (*s == '[') {
			char *end = strchr(s, ']');
			if (end) {
				char section[256];
				size_t len = (size_t)(end - s - 1);
				if (len >= sizeof section) len = sizeof section - 1;
				memcpy(section, s + 1, len);
				section[len] = '\0';
				lowercase_meow(section);
				in_pkgs = (strcmp(section, "packages") == 0 || strcmp(section, "pkgs") == 0 ||
				           strcmp(section, "systempackages") == 0 || strcmp(section, "installed") == 0 ||
				           strcmp(section, "world") == 0);
			}
			continue;
		}
		char *eq = strchr(s, '=');
		char *colon = strchr(s, ':');
		char *sep = NULL;
		if (eq && (!colon || eq < colon)) sep = eq;
		else if (colon) sep = colon;
		if (sep) {
			*sep = '\0';
			char *key = trim_whiskers(s);
			char *val = trim_whiskers(sep + 1);
			if (is_decl_pkg_key(key)) {
				in_pkgs = 1;
				if (*val) parse_decl_tokens(val, desired);
			} else {
				in_pkgs = 0;
			}
			continue;
		}
		if (in_pkgs) {
			if (s[0] == '-' || s[0] == '*' || s[0] == '+') parse_decl_tokens(s + 1, desired);
			else parse_decl_tokens(s, desired);
		} else {
			/* flat list of package names */
			parse_decl_tokens(s, desired);
		}
	}
	fclose(f);
	return 0;
}

static int parse_declarative_config(config *c, meow_list *desired) {
	const char *path = declarative_config_path(c);
	if (is_a_file(path)) return parse_lua_declarative_config(c, path, desired);
	const char *legacy = declarative_config_legacy_path(c);
	if (is_a_file(legacy)) return parse_legacy_declarative_config(legacy, desired);
	error("could not open declarative config %s (or legacy %s)", path, legacy);
	return -1;
}

static void systemctl_thing(config *c, const char *svc, int user, int enable) {
	char bin[48];
	snprintf(bin, sizeof bin, "systemctl");
	char *argv[8];
	int ai = 0;
	argv[ai++] = bin;
	if (user) argv[ai++] = (char *)"--user";
	argv[ai++] = enable ? (char *)"enable" : (char *)"disable";
	argv[ai++] = (char *)"--now";
	argv[ai++] = (char *)svc;
	argv[ai] = NULL;
	(void)c;
	char *out = NULL;
	run_and_grab_quiet(argv, &out);
	if (out) free(out);
}

static void enable_legacy_service_list(config *c, const char *path, int user) {
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[8192];
	while (fgets(line, sizeof line, f)) {
		char *hash = strchr(line, '#');
		if (hash) *hash = '\0';
		char *s = trim_whiskers(line);
		if (!*s) continue;
		char *tok = strtok(s, " \t,;");
		while (tok) {
			if (strstr(tok, "\\n")) {
				char buf[8192];
				snprintf(buf, sizeof buf, "%s", tok);
				char *p = buf;
				while ((p = strstr(p, "\\n")) != NULL) { p[0] = ' '; p[1] = ' '; p += 2; }
				char *t2 = strtok(buf, " \t,;");
				while (t2) {
					if (strstr(t2, ".service")) systemctl_thing(c, t2, user, 1);
					t2 = strtok(NULL, " \t,;");
				}
			} else if (strstr(tok, ".service")) {
				systemctl_thing(c, tok, user, 1);
			}
			tok = strtok(NULL, " \t,;");
		}
	}
	fclose(f);
}

static void lua_add_service_values(lua_State *L, int idx, meow_list *out) {
	static const char *keys[] = { "services", "system", "user", "units", NULL };
	int found = 0;
	int i;
	idx = lua_stack_index(L, idx);
	if (lua_istable(L, idx)) {
		for (i = 0; keys[i]; i++) {
			lua_getfield(L, idx, keys[i]);
			if (lua_isstring(L, -1) || lua_istable(L, -1)) {
				lua_add_string_values(L, -1, out);
				found = 1;
			}
			lua_pop(L, 1);
		}
		if (found) return;
	}
	lua_add_string_values(L, idx, out);
}

static void apply_lua_service_list(config *c, const char *path, int user) {
	if (!is_a_file(path)) return;
	lua_State *L = open_lua_config(path);
	if (!L) return;
	meow_list units;
	memset(&units, 0, sizeof units);
	lua_add_service_values(L, -1, &units);
	int i;
	for (i = 0; i < units.n; i++) {
		if (strstr(units.v[i], ".service")) systemctl_thing(c, units.v[i], user, 1);
	}
	meow_list_free(&units);
	lua_close(L);
}

static void write_decconfig_target(config *c, const char *target, const char *content,
                                   long clen, mode_t mode, long uid, long gid) {
	char rooted[4096];
	if (target[0] == '~') {
		const char *home = getenv("HOME");
		if (!home || !*home) home = "/";
		if (target[1] == '/')
			snprintf(rooted, sizeof rooted, "%s%s", home, target + 1);
		else
			snprintf(rooted, sizeof rooted, "%s/%s", home, target + 1);
	} else if (c && c->rootdir && strcmp(c->rootdir, "/") != 0) {
		snprintf(rooted, sizeof rooted, "%s/%s", c->rootdir, target[0] == '/' ? target + 1 : target);
	} else {
		snprintf(rooted, sizeof rooted, "%s", target);
	}
	struct stat st;
	int exists = stat(rooted, &st) == 0;
	if (mode == (mode_t)-1) mode = exists ? (st.st_mode & 07777) : 0644;
	if (exists) {
		if (uid < 0) uid = (long)st.st_uid;
		if (gid < 0) gid = (long)st.st_gid;
	}
	char parent[4096];
	snprintf(parent, sizeof parent, "%s", rooted);
	char *slash = strrchr(parent, '/');
	if (slash) *slash = '\0';
	if (!exists && (uid < 0 || gid < 0)) {
		char probe[4096];
		snprintf(probe, sizeof probe, "%s", parent);
		struct stat pst;
		while (stat(probe, &pst) != 0) {
			char *s2 = strrchr(probe, '/');
			if (!s2) break;
			if (s2 == probe) { probe[1] = '\0'; break; }
			*s2 = '\0';
		}
		if (stat(probe, &pst) == 0) {
			if (uid < 0) uid = (long)pst.st_uid;
			if (gid < 0) gid = (long)pst.st_gid;
		}
	}
	if (slash) make_dirs_go_brrr(parent, 0755);
	if (spit_file(rooted, content ? content : "", clen, mode) == 0) {
		if (uid >= 0 && gid >= 0) chown(rooted, (uid_t)uid, (gid_t)gid);
		msg("wrote %s", rooted);
	} else {
		error("could not write %s", rooted);
	}
}

static mode_t lua_decconfig_mode(lua_State *L, int idx) {
	mode_t mode = (mode_t)-1;
	idx = lua_stack_index(L, idx);
	lua_getfield(L, idx, "mode");
	if (lua_isstring(L, -1)) {
		const char *s = lua_tostring(L, -1);
		if (s && *s) mode = (mode_t)strtol(s, NULL, 8);
	} else if (lua_isnumber(L, -1)) {
		mode = (mode_t)lua_tonumber(L, -1);
	}
	lua_pop(L, 1);
	return mode;
}

static void lua_decconfig_owner(lua_State *L, int idx, long *uid, long *gid) {
	*uid = -1;
	*gid = -1;
	idx = lua_stack_index(L, idx);
	lua_getfield(L, idx, "uid");
	if (lua_isnumber(L, -1)) *uid = (long)lua_tonumber(L, -1);
	lua_pop(L, 1);
	lua_getfield(L, idx, "gid");
	if (lua_isnumber(L, -1)) *gid = (long)lua_tonumber(L, -1);
	lua_pop(L, 1);
}

static void write_lua_decconfig_spec(config *c, lua_State *L, int idx) {
	idx = lua_stack_index(L, idx);
	char target[4096] = "";
	lua_getfield(L, idx, "target");
	if (lua_isstring(L, -1)) {
		const char *t = lua_tostring(L, -1);
		if (t) snprintf(target, sizeof target, "%s", t);
	}
	lua_pop(L, 1);
	if (!target[0]) return;
	lua_getfield(L, idx, "content");
	size_t clen = 0;
	const char *content = lua_tolstring(L, -1, &clen);
	mode_t mode = lua_decconfig_mode(L, idx);
	long uid, gid;
	lua_decconfig_owner(L, idx, &uid, &gid);
	write_decconfig_target(c, target, content, (long)clen, mode, uid, gid);
	lua_pop(L, 1);
}

static void write_lua_decconfig_file(config *c, const char *path) {
	lua_State *L = open_lua_config(path);
	if (!L) return;
	if (!lua_istable(L, -1)) {
		error("lua decconfig %s: expected a table", path);
		lua_close(L);
		return;
	}
	int idx = lua_stack_index(L, -1);
	lua_getfield(L, idx, "target");
	int single = lua_isstring(L, -1);
	lua_pop(L, 1);
	if (single) {
		write_lua_decconfig_spec(c, L, idx);
	} else {
		lua_pushnil(L);
		while (lua_next(L, idx) != 0) {
			if (lua_istable(L, -1)) write_lua_decconfig_spec(c, L, -1);
			lua_pop(L, 1);
		}
	}
	lua_close(L);
}

static void write_legacy_decconfig_file(config *c, const char *path) {
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[8192];
	char target[4096] = "";
	char mode[64] = "";
	/* content accumulator */
	char *content = NULL;
	size_t clen = 0, ccap = 0;
	int collecting = 0;
	/* We support:
	   target <path>
	   mode <octal>
	   content <<
	   ...
	   <<
	*/
	while (fgets(line, sizeof line, f)) {
		char *s = trim_whiskers(line);
		if (!collecting) {
			if (*s == '\0' || *s == '#') continue;
			if (strncmp(s, "target", 6) == 0) {
				char *p = s + 6;
				while (*p == ' ' || *p == '=') p++;
				snprintf(target, sizeof target, "%s", trim_whiskers(p));
				continue;
			}
			if (strncmp(s, "mode", 4) == 0) {
				char *p = s + 4;
				while (*p == ' ' || *p == '=') p++;
				snprintf(mode, sizeof mode, "%s", trim_whiskers(p));
				continue;
			}
			if (strncmp(s, "content", 7) == 0) {
				char *p = s + 7;
				while (*p == ' ' || *p == '=') p++;
				if (strncmp(p, "<<", 2) == 0) {
					collecting = 1;
					clen = 0;
					if (content) { free(content); content = NULL; }
					continue;
				}
			}
			continue;
		} else {
			if (strcmp(s, "<<") == 0 || strcmp(s, "<<EOF") == 0) {
				collecting = 0;
				/* write accumulated content to target */
				if (target[0]) {
					mode_t m = mode[0] ? (mode_t)strtol(mode, NULL, 8) : (mode_t)-1;
					write_decconfig_target(c, target, content, (long)clen, m, -1, -1);
				}
				continue;
			}
			/* accumulate line */
			size_t ll = strlen(line);
			if (clen + ll + 2 > ccap) {
				ccap = ccap ? ccap * 2 : 4096;
				while (clen + ll + 2 > ccap) ccap *= 2;
				content = grow_mem(content, ccap);
			}
			memcpy(content + clen, line, ll);
			clen += ll;
			content[clen++] = '\n';
			content[clen] = '\0';
		}
	}
	fclose(f);
	if (content) free(content);
}

static void make_service_list(config *c, const char *path, int user) {
	if (is_a_file(path)) return;
	char *out = NULL;
	char *argv[9];
	int ai = 0;
	argv[ai++] = (char *)"systemctl";
	if (user) argv[ai++] = (char *)"--user";
	argv[ai++] = (char *)"list-unit-files";
	argv[ai++] = (char *)"--type=service";
	argv[ai++] = (char *)"--state=enabled";
	argv[ai++] = (char *)"--no-pager";
	argv[ai++] = (char *)"--no-legend";
	argv[ai] = NULL;
	if (run_and_grab_quiet(argv, &out) != 0 || !out) return;
	FILE *f = fopen(path, "w");
	if (!f) { free(out); return; }
	fprintf(f, "-- generated by nya. meow.\nreturn {\n");
	char *p = out;
	while (*p) {
		char *nl = strchr(p, '\n');
		size_t l = nl ? (size_t)(nl - p) : strlen(p);
		char line[1024];
		if (l >= sizeof line) l = sizeof line - 1;
		memcpy(line, p, l);
		line[l] = '\0';
		char *tok = strtok(line, " \t");
		if (tok && strstr(tok, ".service")) fprintf(f, "    \"%s\",\n", tok);
		if (!nl) break;
		p = nl + 1;
	}
	fprintf(f, "}\n");
	fclose(f);
	free(out);
}

static void apply_decconfig_dir(config *c, const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		char p[4096];
		snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (ends_with(de->d_name, ".lua")) write_lua_decconfig_file(c, p);
		else if (ends_with(de->d_name, ".nya")) write_legacy_decconfig_file(c, p);
	}
	closedir(d);
}

static void apply_decconfig_things(config *c) {
	char svcd[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") != 0) snprintf(svcd, sizeof svcd, "%s/nya/services", c->rootdir);
	else snprintf(svcd, sizeof svcd, "/nya/services");
	make_dirs_go_brrr(svcd, 0755);
	char lua_path[4096], old_path[4096];
	snprintf(lua_path, sizeof lua_path, "%s/system.lua", svcd);
	snprintf(old_path, sizeof old_path, "%s/system.nya", svcd);
	if (!is_a_file(lua_path) && !is_a_file(old_path)) make_service_list(c, lua_path, 0);
	if (is_a_file(lua_path)) apply_lua_service_list(c, lua_path, 0);
	else if (is_a_file(old_path)) enable_legacy_service_list(c, old_path, 0);

	snprintf(lua_path, sizeof lua_path, "%s/user.lua", svcd);
	snprintf(old_path, sizeof old_path, "%s/user.nya", svcd);
	if (!is_a_file(lua_path) && !is_a_file(old_path)) make_service_list(c, lua_path, 1);
	if (is_a_file(lua_path)) apply_lua_service_list(c, lua_path, 1);
	else if (is_a_file(old_path)) enable_legacy_service_list(c, old_path, 1);

	char decdir[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") != 0) snprintf(decdir, sizeof decdir, "%s/nya/decconfig", c->rootdir);
	else snprintf(decdir, sizeof decdir, "/nya/decconfig");
	make_dirs_go_brrr(decdir, 0755);
	apply_decconfig_dir(c, decdir);
	char sub[4096];
	snprintf(sub, sizeof sub, "%s/system", decdir);
	make_dirs_go_brrr(sub, 0755);
	apply_decconfig_dir(c, sub);
	snprintf(sub, sizeof sub, "%s/user", decdir);
	make_dirs_go_brrr(sub, 0755);
	apply_decconfig_dir(c, sub);
	snprintf(sub, sizeof sub, "%s/migrated", decdir);
	make_dirs_go_brrr(sub, 0755);
	apply_decconfig_dir(c, sub);

	/* well known daemons */
	const char *known[][2] = {
		{"tailscale", "tailscaled"},
		{"docker", "docker"},
		{"openssh", "sshd"},
		{"nginx", "nginx"},
		{"httpd", "httpd"},
		{"mariadb", "mariadb"},
		{"postgresql", "postgresql"},
		{NULL, NULL}
	};
	int i;
	for (i = 0; known[i][0]; i++) {
		char binpath[4096];
		if (c && c->rootdir && strcmp(c->rootdir, "/") != 0)
			snprintf(binpath, sizeof binpath, "%s/usr/bin/%s", c->rootdir, known[i][0]);
		else
			snprintf(binpath, sizeof binpath, "/usr/bin/%s", known[i][0]);
		if (is_a_file(binpath) || is_a_file(known[i][0])) {
			systemctl_thing(c, known[i][1], 0, 1);
		}
	}
}

// declarative mode: /nya/config.lua says what you want, nya tries to make it true.
int apply_declarative_stuff(config *c) {
	const char *cfgpath = declarative_config_path(c);
	const char *legacy_cfg = declarative_config_legacy_path(c);
	if (!is_a_file(cfgpath) && !is_a_file(legacy_cfg)) {
		const char *wd = declarative_world_dir(c);
		char wpath[4096];
		snprintf(wpath, sizeof wpath, "%s/packages", wd);
		if (!is_a_file(wpath)) {
			error("declarative config %s not found (create it, or run 'nya --readpkg' first)", cfgpath);
			return 1;
		}
		make_dirs_go_brrr(c->rootdir, 0755);
		char parent[4096];
		snprintf(parent, sizeof parent, "%s", cfgpath);
		char *slash = strrchr(parent, '/');
		if (slash) { *slash = '\0'; make_dirs_go_brrr(parent, 0755); }
		FILE *src = fopen(wpath, "r");
		FILE *dst = fopen(cfgpath, "w");
		if (!src || !dst) {
			if (src) fclose(src);
			if (dst) fclose(dst);
			error("could not create %s", cfgpath);
			return 1;
		}
		fprintf(dst, "-- generated by nya from /nya/world/packages\n");
		fprintf(dst, "return {\n    packages = {\n");
		char line[4096];
		while (fgets(line, sizeof line, src)) {
			char *s = trim_whiskers(line);
			if (!*s || *s == '#') continue;
			char *space = strchr(s, ' ');
			if (space) *space = '\0';
			fprintf(dst, "        \"%s\",\n", s);
		}
		fprintf(dst, "    },\n}\n");
		fclose(src);
		fclose(dst);
		msg("generated %s from world packages", cfgpath);
	}
	meow_list desired;
	memset(&desired, 0, sizeof desired);
	if (parse_declarative_config(c, &desired) != 0) {
		meow_list_free(&desired);
		return 1;
	}
	if (desired.n == 0) {
		msg("no packages declared; running --makeconf to seed config.lua from this system");
		make_conf_stuff(c);
		meow_list_free(&desired);
		memset(&desired, 0, sizeof desired);
		parse_declarative_config(c, &desired);
	}
	if (desired.n == 0) {
		warn("no packages declared in %s; skipping install/removal", cfgpath);
		meow_list_free(&desired);
		return 0;
	}

	const char *wd = declarative_world_dir(c);
	make_dirs_go_brrr(wd, 0755);
	char wpath[4096];
	snprintf(wpath, sizeof wpath, "%s/packages", wd);
	FILE *wf = fopen(wpath, "w");
	if (wf) {
		int i;
		for (i = 0; i < desired.n; i++) fprintf(wf, "%s\n", desired.v[i]);
		fclose(wf);
	}
	/* keep existing dependency info; do not truncate /nya/world/depends */

	/* install missing desired packages */
	meow_list missing;
	memset(&missing, 0, sizeof missing);
	int i;
	for (i = 0; i < desired.n; i++) {
		pkg *l = find_local_pkg(desired.v[i]);
		if (!l) {
			int found = 0;
			int j;
			for (j = 0; j < g_n_installed; j++) {
				if (g_installed_pkgs[j]->base && strcmp(g_installed_pkgs[j]->base, desired.v[i]) == 0) {
					found = 1;
					break;
				}
			}
			if (!found) meow_list_add(&missing, desired.v[i]);
		}
	}
	int rc = 0;
	meow_list saved_order = c->pkgorder;
	memset(&c->pkgorder, 0, sizeof c->pkgorder);
	meow_list_add(&c->pkgorder, "repos");
	if (missing.n > 0) {
		meow_txn t;
		start_txn_thing(&t, c);
		if (plan_install(c, (const char **)missing.v, missing.n, &t, NULL) != 0) {
			free_txn_thing(&t);
			meow_list_free(&missing);
			meow_list_free(&desired);
			meow_list_free(&c->pkgorder);
			c->pkgorder = saved_order;
			return 1;
		}
		if (t.nadd > 0) {
			rc = send_it(c, &t, 0);
		}
		free_txn_thing(&t);
	}
	meow_list_free(&c->pkgorder);
	c->pkgorder = saved_order;
	meow_list_free(&missing);

	if (rc == 0 && g_prune_orphans) {
		int rc2 = yeet_unneeded_stuff(c);
		if (rc2 != 0) rc = rc2;
	} else if (rc == 0) {
		msg("skipping removal of unlisted packages (use 'nya rebuild --prune' to prune)");
	}

	meow_list_free(&desired);
	apply_decconfig_things(c);
	msg("declarative apply complete mreow~");
	return rc;
}

static const char *declarative_migrated_dir(config *c) {
	static char buf[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") == 0) return "/nya/decconfig/migrated";
	snprintf(buf, sizeof buf, "%s/nya/decconfig/migrated", c ? c->rootdir : "/");
	return buf;
}

static void lua_write_quoted(FILE *f, const char *s) {
	fputc('"', f);
	for (; s && *s; s++) {
		if (*s == '"' || *s == '\\') fputc('\\', f);
		fputc(*s, f);
	}
	fputc('"', f);
}

static int looks_like_binary(const char *data, size_t len) {
	size_t i;
	for (i = 0; i < len; i++) {
		if (data[i] == '\0') return 1;
	}
	return 0;
}

static int scan_one_config(config *c, const char *path, int *count) {
	struct stat st;
	if (lstat(path, &st) != 0) return 0;
	if (!S_ISREG(st.st_mode)) return 0;
	if (st.st_size <= 0 || st.st_size > 512 * 1024) return 0;
	long len = 0;
	char *data = slurp_file(path, &len);
	if (!data) return 0;
	if (looks_like_binary(data, (size_t)len)) {
		free(data);
		return 0;
	}
	const char *dir = declarative_migrated_dir(c);
	make_dirs_go_brrr(dir, 0755);
	char slug[512];
	size_t o = 0;
	size_t i;
	for (i = 0; path[i] && o + 1 < sizeof slug; i++) {
		unsigned char ch = (unsigned char)path[i];
		slug[o++] = (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') ? (char)ch : '_';
	}
	slug[o] = '\0';
	char hash[65];
	hashy_buffer(path, strlen(path), hash);
	char outpath[4600];
	snprintf(outpath, sizeof outpath, "%s/%.160s-%.12s.lua", dir, slug, hash);
	FILE *f = fopen(outpath, "w");
	if (!f) {
		free(data);
		return 0;
	}
	int level = 0;
	char eq[32] = "";
	for (;;) {
		char close[64];
		snprintf(close, sizeof close, "]%s]", eq);
		if (!memmem(data, (size_t)len, close, strlen(close))) break;
		if (level >= 16) break;
		level++;
		memset(eq, '=', (size_t)level);
		eq[level] = '\0';
	}
	fprintf(f, "-- migrated from %s by nya --makeconfig. meow.\n", path);
	fprintf(f, "return {\n    target = ");
	lua_write_quoted(f, path);
	fprintf(f, ",\n    content = [%s[", eq);
	fwrite(data, 1, (size_t)len, f);
	fprintf(f, "]%s],\n", eq);
	fprintf(f, "}\n");
	fclose(f);
	mode_t lua_mode = (st.st_mode & S_IROTH) ? 0644 : 0600;
	chmod(outpath, lua_mode);
	free(data);
	(*count)++;
	return 1;
}

static int scan_config_patterns(config *c, const char **patterns, int *count) {
	int found = 0;
	int i;
	for (i = 0; patterns[i]; i++) {
		glob_t g;
		if (glob(patterns[i], 0, NULL, &g) != 0) continue;
		size_t j;
		for (j = 0; j < g.gl_pathc; j++) {
			if (scan_one_config(c, g.gl_pathv[j], count)) found++;
		}
		globfree(&g);
	}
	return found;
}

static const char *scan_home_dir(void) {
	const char *user = who_asked_for_this();
	struct passwd *pw = user ? getpwnam(user) : NULL;
	if (pw && pw->pw_dir && *pw->pw_dir) return pw->pw_dir;
	const char *home = getenv("HOME");
	return (home && *home) ? home : NULL;
}

static int migrate_known_configs(config *c) {
	const char *dir = declarative_migrated_dir(c);
	make_dirs_go_brrr(dir, 0755);
	static const char *system_patterns[] = {
		"/etc/doas.conf",
		"/etc/sudo.conf",
		"/etc/sudoers",
		"/etc/pacman.conf",
		"/etc/pacman.d/mirrorlist",
		"/etc/fstab",
		"/etc/crypttab",
		"/etc/hostname",
		"/etc/hosts",
		"/etc/locale.conf",
		"/etc/vconsole.conf",
		"/etc/timezone",
		"/etc/systemd/*.conf",
		"/etc/systemd/system/*.service",
		"/etc/systemd/user/*.service",
		"/etc/NetworkManager/*.conf",
		"/etc/NetworkManager/conf.d/*.conf",
		"/etc/pipewire/*.conf",
		"/etc/pipewire/pipewire.conf.d/*.conf",
		"/etc/wireplumber/*.conf",
		"/etc/X11/xorg.conf",
		"/etc/X11/xorg.conf.d/*.conf",
		"/etc/modprobe.d/*.conf",
		"/etc/modules-load.d/*.conf",
		"/etc/sysctl.d/*.conf",
		"/etc/udev/rules.d/*.rules",
		"/etc/ssh/ssh_config",
		"/etc/ssh/sshd_config",
		"/etc/ssh/sshd_config.d/*.conf",
		"/etc/dnsmasq.conf",
		"/etc/dhcpcd.conf",
		"/etc/nginx/nginx.conf",
		"/etc/docker/daemon.json",
		"/etc/libvirt/*.conf",
		"/etc/fonts/local.conf",
		"/etc/fonts/conf.d/*.conf",
		NULL
	};
	static const char *user_suffixes[] = {
		"hypr/*.conf",
		"niri/*.kdl",
		"sway/config",
		"i3/config",
		"waybar/*.jsonc",
		"waybar/*.css",
		"mako/config",
		"dunst/dunstrc",
		"rofi/*.rasi",
		"fuzzel/fuzzel.ini",
		"kitty/*.conf",
		"alacritty/*.toml",
		"foot/foot.ini",
		"starship.toml",
		"gtk-3.0/settings.ini",
		"gtk-4.0/settings.ini",
		"qt5ct/qt5ct.conf",
		"qt6ct/qt6ct.conf",
		"fish/config.fish",
		"nvim/init.lua",
		"git/config",
		"systemd/user/*.service",
		"pipewire/*.conf",
		NULL
	};
	int count = 0;
	scan_config_patterns(c, system_patterns, &count);
	const char *home = scan_home_dir();
	if (home) {
		char base[4096];
		const char *xdg = getenv("XDG_CONFIG_HOME");
		if (xdg && *xdg) snprintf(base, sizeof base, "%s", xdg);
		else snprintf(base, sizeof base, "%s/.config", home);
		int i;
		for (i = 0; user_suffixes[i]; i++) {
			char pattern[4600];
			snprintf(pattern, sizeof pattern, "%s/%s", base, user_suffixes[i]);
			scan_config_patterns(c, (const char *[]){ pattern, NULL }, &count);
		}
	}
	if (count > 0) msg("migrated %d known config(s) into %s", count, dir);
	else msg("no known system configs found to migrate");
	return count;
}

int migrate_configs_stuff(config *c) {
	migrate_known_configs(c);
	return 0;
}

int make_conf_stuff(config *c) {	char nyadir[4096];
	if (c && c->rootdir && strcmp(c->rootdir, "/") != 0) snprintf(nyadir, sizeof nyadir, "%s/nya", c->rootdir);
	else snprintf(nyadir, sizeof nyadir, "/nya");
	make_dirs_go_brrr(nyadir, 0755);
	make_dirs_go_brrr(declarative_world_dir(c), 0755);
	if (save_world_stuff(c) != 0) {
		warn("could not read installed packages; continuing");
	}

	/* convert installed (non-core) packages to config.lua */
	char cfgpath[4096];
	snprintf(cfgpath, sizeof cfgpath, "%s/config.lua", nyadir);
	meow_list seen;
	memset(&seen, 0, sizeof seen);
	FILE *dst = fopen(cfgpath, "w");
	if (dst) {
		fprintf(dst, "-- Declarative package list (generated by nya --makeconf)\n");
		fprintf(dst, "-- Core/system packages are intentionally omitted\n");
		fprintf(dst, "return {\n    packages = {\n");
		int i;
		for (i = 0; i < g_n_installed; i++) {
			pkg *p = g_installed_pkgs[i];
			if (!p || !p->name) continue;
			if (p->repo) {
				if (same_ignoring_case(p->repo, "core") || same_ignoring_case(p->repo, "core-testing") ||
				    same_ignoring_case(p->repo, "core-debug") || same_ignoring_case(p->repo, "core-staging"))
					continue;
			}
			/* skip library packages */
			char *lowname = lowercase_dupe(p->name);
			char *lowbase = (p->base && *p->base) ? lowercase_dupe(p->base) : NULL;
			int islib = strncmp(lowname, "lib", 3) == 0 || (lowbase && strncmp(lowbase, "lib", 3) == 0);
			free(lowname);
			free(lowbase);
			if (islib) continue;
			/* installed entries carry repo 'local'; skip ones that actually come from core repos */
			pkg *s = find_sync_pkg(p->name);
			if (s) {
				if (same_ignoring_case(s->repo, "core") || same_ignoring_case(s->repo, "core-testing") ||
				    same_ignoring_case(s->repo, "core-debug") || same_ignoring_case(s->repo, "core-staging"))
					continue;
			}
			const char *nm = (p->base && *p->base) ? p->base : p->name;
			if (meow_list_has(&seen, nm)) continue;
			meow_list_add(&seen, nm);
			fprintf(dst, "        \"%s\",\n", nm);
		}
		fprintf(dst, "    },\n}\n");
		fclose(dst);
		msg("wrote %s", cfgpath);
	}
	meow_list_free(&seen);

	/* service lists */
	char svcdir[4096];
	snprintf(svcdir, sizeof svcdir, "%s/services", nyadir);
	make_dirs_go_brrr(svcdir, 0755);
	char spath[4096];
	char *out = NULL;
	char *argv_sys[] = { "systemctl", "list-unit-files", "--type=service", "--state=enabled", "--no-pager", "--no-legend", NULL };
	if (run_and_grab_quiet(argv_sys, &out) == 0 && out) {
		snprintf(spath, sizeof spath, "%s/system.lua", svcdir);
		FILE *f = fopen(spath, "w");
		if (f) {
			fprintf(f, "-- generated by nya --makeconf. meow.\nreturn {\n");
			char *p = out;
			while (*p) {
				char *nl = strchr(p, '\n');
				size_t l = nl ? (size_t)(nl - p) : strlen(p);
				char line[1024];
				if (l >= sizeof line) l = sizeof line - 1;
				memcpy(line, p, l);
				line[l] = '\0';
				char *tok = strtok(line, " \t");
				if (tok && strstr(tok, ".service")) {
					fprintf(f, "    \"%s\",\n", tok);
				}
				if (!nl) break;
				p = nl + 1;
			}
			fprintf(f, "}\n");
			fclose(f);
			msg("wrote %s", spath);
		}
		free(out);
		out = NULL;
	}
	char *argv_user[] = { "systemctl", "--user", "list-unit-files", "--type=service", "--state=enabled", "--no-pager", "--no-legend", NULL };
	if (run_and_grab_quiet(argv_user, &out) == 0 && out) {
		snprintf(spath, sizeof spath, "%s/user.lua", svcdir);
		FILE *f = fopen(spath, "w");
		if (f) {
			fprintf(f, "-- generated by nya --makeconf. meow.\nreturn {\n");
			char *p = out;
			while (*p) {
				char *nl = strchr(p, '\n');
				size_t l = nl ? (size_t)(nl - p) : strlen(p);
				char line[1024];
				if (l >= sizeof line) l = sizeof line - 1;
				memcpy(line, p, l);
				line[l] = '\0';
				char *tok = strtok(line, " \t");
				if (tok && strstr(tok, ".service")) {
					fprintf(f, "    \"%s\",\n", tok);
				}
				if (!nl) break;
				p = nl + 1;
			}
			fprintf(f, "}\n");
			fclose(f);
			msg("wrote %s", spath);
		}
		free(out);
		out = NULL;
	}

	/* example decconfig template */
	char decdir[4096];
	snprintf(decdir, sizeof decdir, "%s/decconfig", nyadir);
	make_dirs_go_brrr(decdir, 0755);
	char example[4096];
	snprintf(example, sizeof example, "%s/example.lua", decdir);
	if (!is_a_file(example)) {
		FILE *e = fopen(example, "w");
		if (e) {
			fprintf(e, "-- declarative config example. meow.\n");
			fprintf(e, "return {\n");
			fprintf(e, "    target = \"/etc/example.conf\",\n");
			fprintf(e, "    content = [[\n");
			fprintf(e, "example content\n");
			fprintf(e, "]],\n");
			fprintf(e, "}\n");
			fclose(e);
		}
	}

	migrate_known_configs(c);
	msg("makeconf complete mreow~: review %s", nyadir);
	return 0;
}
