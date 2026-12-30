#!/usr/bin/env python3
"""Add --resign-only <App.app> recursive Mach-O ad-hoc resigner to redwood_fpdec.c."""
import os

src = "/root/yx/store16_stage/fp_src/redwood_fpdec.c"
txt = open(src, "r", encoding="utf-8", errors="ignore").read()
bak = src + ".bak_pre_resign_only"
if not os.path.exists(bak):
    open(bak, "w", encoding="utf-8").write(txt)

if "yukino_resign_only_tree" not in txt:
    helper = r'''
static int
yukino_resign_one_file(const char *path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) return 0;
	uint32_t magic = 0;
	ssize_t r = read(fd, &magic, 4);
	close(fd);
	if (r != 4 || magic != MH_MAGIC_64) return 0;

	char tmp[PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s.yukresign", path);
	unlink(tmp);
	int sfd = open(path, O_RDONLY);
	if (sfd < 0) return -1;
	int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (dfd < 0) { close(sfd); return -1; }
	uint8_t buf[65536];
	ssize_t n;
	int io_err = 0;
	while ((n = read(sfd, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(dfd, buf + off, (size_t)(n - off));
			if (w <= 0) { io_err = 1; break; }
			off += w;
		}
		if (io_err) break;
	}
	close(sfd);
	close(dfd);
	if (io_err) { unlink(tmp); return -1; }

	rw_fpdec_err_t rc = yukino_builtin_adhoc_resign(path, tmp);
	if (rc != RW_FPDEC_OK) {
		unlink(tmp);
		return -1;
	}
	chmod(tmp, 0755);
	chown(tmp, 501, 501);
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 1;
}

static void
yukino_resign_only_tree(const char *dir, int *ok_cnt, int *fail_cnt)
{
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		char full[PATH_MAX];
		snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			yukino_resign_only_tree(full, ok_cnt, fail_cnt);
		} else if (S_ISREG(st.st_mode) && st.st_size >= 4096) {
			int r = yukino_resign_one_file(full);
			if (r > 0) (*ok_cnt)++;
			else if (r < 0) (*fail_cnt)++;
		}
	}
	closedir(d);
}
'''
    import re
    m = re.search(r'\bint\s+main\s*\([^\)]*\)\s*\{', txt)
    assert m, "main() not found in redwood_fpdec.c"
    idx = m.start()
    m_open = m.end()
    cli_hook = r'''
	if (argc >= 3 && strcmp(argv[1], "--resign-only") == 0) {
		int ok_cnt = 0, fail_cnt = 0;
		yukino_resign_only_tree(argv[2], &ok_cnt, &fail_cnt);
		printf("{\"ok\":true,\"resigned\":%d,\"failed\":%d,\"path\":\"%s\"}\n", ok_cnt, fail_cnt, argv[2]);
		return (ok_cnt > 0) ? 0 : 1;
	}
'''
    txt = txt[:idx] + helper + "\n" + txt[idx:m_open] + cli_hook + txt[m_open:]
    open(src, "w", encoding="utf-8").write(txt)
    print("PATCH_FPDEC_RESIGN_ONLY_OK")
else:
    print("FPDEC_ALREADY_PATCHED")
