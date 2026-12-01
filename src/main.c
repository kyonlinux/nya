// main.c — the whole program starts here. no, really. that's it.
//
//   /\_/\
//  ( o.o )  nya
//   > ^ <
//
// hire me cloudflare PLEASE

#include "nya.h"
#include <curl/curl.h>

// isatty = "am i talking to a human or a pipe?" colors only for humans.
int main(int argc, char **argv) {
	g_pretty_colors = isatty(STDOUT_FILENO);
	curl_global_init(CURL_GLOBAL_DEFAULT);
	int rc = nya_main(argc, argv);
	curl_global_cleanup();
	return rc;
}

// hire me cloudflare PLEASE
// i can write C and cat memes. what more do you want.
