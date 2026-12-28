// nya.h — the sacred scroll of declarations. every .c file reads this and nods.
// if you rename something here, rename it everywhere or the linker will scream at you.

#ifndef NYA_H
#define NYA_H

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <termios.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <fnmatch.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/file.h>
#include <strings.h>

#define NYA_VERSION "6.3.0"

// meow_list is a growable array of strings. the cat's toy box.
typedef struct {
	char **v;
	int n;
	int cap;
} meow_list;

void meow_list_add(meow_list *s, const char *x);
void meow_list_add_own(meow_list *s, char *x);
void meow_list_free(meow_list *s);
int meow_list_has(const meow_list *s, const char *x);
void meow_list_split_ws(const char *line, meow_list *out);

typedef struct meow_map_node {
	char *k;
	void *v;
	struct meow_map_node *next;
} meow_map_node;

// meow_map is a chained hash table. string key -> void *value. no questions.
typedef struct {
	meow_map_node **buckets;
	int n;
} meow_map;

meow_map *new_meow_map(int n);
void meow_map_put(meow_map *m, const char *k, void *v);
void *meow_map_get(meow_map *m, const char *k);
int meow_map_has(meow_map *m, const char *k);
void meow_map_del(meow_map *m, const char *k);
void meow_map_free(meow_map *m);

typedef struct {
	uint32_t s[8];
	uint64_t len;
	uint8_t buf[64];
	size_t blen;
} hashy_ctx;

void hashy_start(hashy_ctx *c);
void hashy_feed(hashy_ctx *c, const void *d, size_t n);
void hashy_finish(hashy_ctx *c, char out[65]);
void hashy_buffer(const void *d, size_t n, char out[65]);
int hashy_file(const char *path, char out[65]);

char *dupe_string(const char *s);
char *dupe_string_n(const char *s, size_t n);
void *gimme_mem(size_t n);
void *gimme_zeroed_mem(size_t n, size_t m);
void *grow_mem(void *p, size_t n);
char *trim_whiskers(char *s);
char *lowercase_meow(char *s);
int same_ignoring_case(const char *a, const char *b);
int begins_with(const char *s, const char *p);
int ends_with(const char *s, const char *p);
char *glue_paths(const char *a, const char *b);
int make_dirs_go_brrr(const char *path, mode_t mode);
char *slurp_file(const char *path, long *len);
int temp_file_next_to(const char *dest, char *tmpl, size_t n);
int spit_file(const char *path, const char *data, long len, mode_t mode);
int is_a_folder(const char *p);
int is_a_file(const char *p);
int file_timestamp(const char *p, time_t *out);
void pretty_bytes(long long bytes, char *out, size_t n);
char *now_string(void);
void yeet_path(const char *path);
int run_thing(char *const argv[]);
int run_and_grab(char *const argv[], char **out);
int run_and_grab_quiet(char *const argv[], char **out);
const char *who_asked_for_this(void);

extern int g_no_questions;
extern int g_yolo_mode;
extern int g_no_cache;
extern int g_rebuild_unused;
extern int g_prune_orphans;
extern int g_pretty_colors;
extern int g_yapping;
extern int g_tiny_user_mode;
extern char *g_user_home;
void log_thing(const char *fmt, ...);
void set_log_thing(const char *path);
void info(const char *fmt, ...);
void warn(const char *fmt, ...);
void error(const char *fmt, ...);
void msg(const char *fmt, ...);
int ask_yes_no(const char *fmt, ...);
void draw_progress_bar(const char *label, long long done, long long total);
void finish_progress_bar(void);
const char *col_bold(void);
const char *col_red(void);
const char *col_green(void);
const char *col_yellow(void);
const char *col_cyan(void);
const char *col_magenta(void);
const char *col_reset(void);

typedef struct meow_reader {
	long (*read)(struct meow_reader *r, void *buf, size_t n);
	void *ctx;
} meow_reader;

long reader_read(meow_reader *r, void *buf, size_t n);
meow_reader *open_file_reader(const char *path);
meow_reader *open_any_reader(const char *path);
meow_reader *open_memory_reader(const void *data, size_t len);
void close_reader(meow_reader *r);
char *reader_read_all(meow_reader *r, long *len);

typedef struct {
	char name[4096];
	char linkname[4096];
	long long size;
	long long mode;
	long long uid;
	long long gid;
	long long mtime;
	int type;
} tar_thing;

typedef struct {
	meow_reader *r;
	char longname[4096];
	char longlink[4096];
	char pax_path[4096];
	char pax_link[4096];
	long long remain;
	long long last_size;
	int need_pad;
	int eof;
} tar_walker;

void tar_init(tar_walker *t, meow_reader *r);
int tar_next(tar_walker *t, tar_thing *e);
long tar_read(tar_walker *t, void *buf, size_t n);
void tar_skip(tar_walker *t);
int tar_safe_path(const char *name, char *out, size_t n);

typedef struct repo {
	char *name;
	meow_list servers;
} repo;

// config is the big bag of settings. if it has a path or a toggle, it's probably here.
typedef struct config {
	char *path;
	char *rootdir;
	char *dbpath;
	char *logfile;
	char *arch;
	char *nyacache;
	char *nixchannel;
	char *aurbase;
	char *sudobin;
	char *hostsrepo;
	meow_list cachedirs;
	meow_list holdpkg;
	meow_list ignorepkg;
	meow_list ignoregrp;
	meow_list siglevel;
	meow_list noupgrade;
	int parallel;
	long refreshage;
	int color;
	int verbosepkglists;
	int aur;
	int nix;
	int declarative;
	int searchaur;
	int searchnix;
	int searchflatpak;
	int searchhost;
	int aurfirst;
	meow_list pkgorder;
	repo **repos;
	int nrepos;
} config;

#define J_NULL 0
#define J_BOOL 1
#define J_NUM 2
#define J_STR 3
#define J_ARR 4
#define J_OBJ 5

config *new_config_thing(void);
void repo_free(repo *r);
config *load_config_thing(const char *path, int *generated);
void free_config_thing(config *c);
int figure_out_arch(config *c);
int steal_pacman_config(config *c, const char *pacpath);
int dump_config_thing(const char *path, config *c, int from_pac);
config *find_config_thing(void);
const char *rooted_path(const config *c, const char *path);
repo *find_repo(config *c, const char *name);
int save_config_thing(const char *path, const char *key, const char *val);
const char *default_config_path(void);

// pkg is the everything-struct: sync, local, AUR, hosts, and file installs all use it.
typedef struct pkg {
	char *repo;
	char *name;
	char *base;
	char *version;
	char *desc;
	char *url;
	char *arch;
	char *packager;
	char *builddate;
	char *installdate;
	long long builddate_ts;
	long long installdate_ts;
	long long csize;
	long long isize;
	char *md5sum;
	char *sha256sum;
	char *pgpsig;
	char *validation;
	char *filename;
	char *mtree_data;
	long mtree_len;
	char mtree_path[4096];
	char *install_data;
	long install_len;
	meow_list provides;
	meow_list depends;
	meow_list optdepends;
	meow_list conflicts;
	meow_list replaces;
	meow_list groups;
	meow_list licenses;
	meow_list backup;
	meow_list owners;
	meow_list files;
	int reason;
	int is_local;
	int is_host;
	int is_url;
	int has_mtree;
	int is_upgrade;
	int is_reinstall;
	int is_dep;
	int files_loaded;
	int install_loaded;
	int nfiles;
	int nowners;
} pkg;

pkg *new_meowpkg(const char *repo);
void free_meowpkg(pkg *p);
int version_fight(const char *a, const char *b);

typedef struct dep_thing {
	char *name;
	char *mod;
	char *ver;
} dep_thing;

int parse_dep_thing(const char *s, dep_thing *d);
void free_dep_thing(dep_thing *d);
int dep_thing_matches(const dep_thing *dep, const char *pkgname, const char *pkgver);
int meowpkg_matches_dep(pkg *p, const dep_thing *dep);

extern pkg **g_repo_pkgs;
extern int g_n_repo_pkgs;
extern pkg **g_installed_pkgs;
extern int g_n_installed;
extern meow_map *g_file_owner;

int load_everything(config *c);
int load_all_sync_dbs(config *c);
int load_everything_light(config *c);
int load_sync_db_light(config *c, const char *dbfile, const char *reponame);
int load_sync_db(config *c, const char *dbfile, const char *reponame);
int load_local_db(config *c);
int load_local_db_light(config *c);
int load_local_pkg_files(config *c, pkg *p);
int load_mtree_thing(pkg *p);
void unload_mtree_thing(pkg *p);
void remove_local_owner(const char *relpath, const char *pkgname);
void prov_key(const char *prov, char *out, size_t n);
meow_list *local_providers(const char *name);
meow_list *sync_providers(const char *name);
pkg *find_sync_pkg(const char *name);
pkg *find_sync_pkg_exact(const char *repo, const char *name);
pkg *find_local_pkg(const char *name);
void build_owner_map(void);
const char *owner_of_file(const char *relpath);
int file_has_other_owner(const char *relpath, const char *pkgname);
void free_owner_map(void);
int write_local_pkg(config *c, pkg *p);
void remove_local_pkg(config *c, const char *name, const char *version);
int check_db_corruption(config *c);
int local_pkg_path(config *c, pkg *p, char *out, size_t n);
meow_map *hashy_mtree_map(const char *data, long len);

int read_pkginfo_thing(const char *data, long len, pkg *p);
int sniff_pkg_archive(config *c, const char *path, pkg *p);

typedef struct download_job {
	char **urls;
	int nurls;
	const char *dest;
	char *data;
	long datalen;
	char err[256];
	int ok;
} download_job;

int download_memory(config *c, const char *url, char **data, long *len);
int download_memory_quick(config *c, const char *url, char **data, long *len, long tmo);
int download_to_file(config *c, const char *url, const char *dest);
int download_many(config *c, download_job *jobs, int n);
int download_from_mirror(config *c, repo *r, const char *rel, const char *dest);
int download_meowpkg(config *c, pkg *p, char *outpath, size_t outlen);
int download_url_thing(config *c, const char *url, const char *dest);
int download_url_quiet(config *c, const char *url, const char *dest);
int find_in_cache(config *c, const char *filename, char *out, size_t n);
int verify_pkg_file(config *c, pkg *p, const char *path);

// meow_txn is "what we intend to change". add/rm arrays plus fast lookup maps.
typedef struct meow_txn {
	config *c;
	pkg **add;
	int nadd;
	pkg **rm;
	int nrm;
	int nosave;
	int recursive;
	int cascade;
	int unneeded;
	meow_map *add_name;
	meow_map *add_prov;
	meow_map *rm_name;
	meow_map *rm_prov;
} meow_txn;

void start_txn_thing(meow_txn *t, config *c);
void free_txn_thing(meow_txn *t);
void txn_add_thing(meow_txn *t, pkg *p);
void txn_rm_thing(meow_txn *t, pkg *p);
int plan_install(config *c, const char **targets, int ntargets, meow_txn *t, meow_list *notfound);
int plan_remove(config *c, const char **targets, int ntargets, int recursive, int nosave, int cascade, int unneeded, meow_txn *t, meow_list *notfound);
int anyone_need_this(config *c, meow_txn *t, pkg *target);
int plan_upgrade(config *c, meow_txn *t);
int prepare_txn_thing(config *c, meow_txn *t);
int check_file_conflicts(config *c, meow_txn *t);
int download_txn_things(config *c, meow_txn *t);
int copy_local_txn_packages(meow_txn *t, const char *outdir);
int send_it(config *c, meow_txn *t, int mode);
int commit_the_chaos(config *c, meow_txn *t);
int install_one_file(config *c, const char *path);
int print_txn_summary(config *c, meow_txn *t, int mode);
int scan_txn_archives(config *c, meow_txn *t);
int has_systemd_junk(meow_txn *t);
void reload_daemons(void);
void poke_drivers(config *c, meow_txn *t);

int refresh_the_databases(config *c, int force);
int search_stuff(config *c, const char **terms, int n, int local);
int info_stuff(config *c, const char **targets, int n, int local, int verbose);
int list_stuff(config *c, int foreign, int deps, int explicit, int orphans, int upgradable);
int files_stuff(config *c, const char **targets, int n);
int check_stuff(config *c, const char **targets, int n, int deep);
int owns_stuff(config *c, const char *path);
int clean_stuff(config *c, int all);
int save_world_stuff(config *c);
int yeet_unneeded_stuff(config *c);
int apply_declarative_stuff(config *c);
int migrate_configs_stuff(config *c);
int make_conf_stuff(config *c);
void world_add_things(config *c, meow_txn *t);
void world_remove_things(config *c, meow_txn *t);

int search_aur(config *c, const char *term, int quiet);
int search_aur_multi(config *c, const char **terms, int n);
int search_aur_any(config *c, const char **terms, int n);
int aur_info_thing(config *c, const char *name);
int build_install_aur(config *c, const char *name, meow_txn *t);
int resolve_and_build_aur(config *c, const char *name);
int aur_has_pkg(config *c, const char *name);
int flatpak_is_here(void);
int update_aur_stuff(config *c, meow_txn *t);
int is_aur_malware(config *c, const char *name);
int search_nix(config *c, const char *term);
int nix_info_thing(config *c, const char *name);
int update_nix(config *c);
int search_nix_any(config *c, const char **terms, int n);
int install_nix(config *c, const char *name);
int run_flatpak(int argc, char **argv);
int search_flatpak(config *c, const char **terms, int n);
int update_flatpak(config *c);
int install_host_thing(config *c, const char *name);
int try_install_host(config *c, const char *name);
int search_hosts(config *c, const char **terms, int n);
int update_hosts(config *c, const char **names, int n);

typedef struct json {
	int type;
	struct json *next;
	char *key;
	char *str;
	double num;
	struct json *child;
} json;

json *json_parse(const char *s, long len);
void json_free(json *j);
json *json_get(json *obj, const char *key);
const char *json_str(json *j);

int nya_main(int argc, char **argv);

#endif
