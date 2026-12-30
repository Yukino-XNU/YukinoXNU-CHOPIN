#pragma once
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#define YUKINO_IPAD_PORT 18080
#define YUKINO_STAGING_DIR "/private/var/mobile/Media/PublicStaging"
#define YUKINO_UPLOAD_PATH "/private/var/mobile/Media/PublicStaging/yukino_upload.ipa"

static uint16_t yukino_rd16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t yukino_rd32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static NSString *
yukino_ipa_extract_bundle_id(const char *ipa_path)
{
	int fd = open(ipa_path, O_RDONLY);
	if (fd < 0) return nil;
	struct stat st;
	if (fstat(fd, &st) != 0 || st.st_size < 22) { close(fd); return nil; }
	off_t fsz = st.st_size;
	size_t tail_len = (fsz > 65557) ? 65557 : (size_t)fsz;
	uint8_t *tail = (uint8_t *)malloc(tail_len);
	if (!tail) { close(fd); return nil; }
	if (pread(fd, tail, tail_len, fsz - (off_t)tail_len) != (ssize_t)tail_len) {
		free(tail); close(fd); return nil;
	}
	/* Find EOCD 0x06054b50 */
	ssize_t eocd = -1;
	for (ssize_t i = (ssize_t)tail_len - 22; i >= 0; i--) {
		if (tail[i] == 0x50 && tail[i+1] == 0x4b && tail[i+2] == 0x05 && tail[i+3] == 0x06) {
			eocd = i;
			break;
		}
	}
	if (eocd < 0) { free(tail); close(fd); return nil; }
	uint32_t cd_size = yukino_rd32(tail + eocd + 12);
	uint32_t cd_off = yukino_rd32(tail + eocd + 16);
	free(tail);
	if (cd_size == 0 || cd_size > 64 * 1024 * 1024 || (off_t)cd_off + (off_t)cd_size > fsz) {
		close(fd); return nil;
	}
	uint8_t *cd = (uint8_t *)malloc(cd_size);
	if (!cd) { close(fd); return nil; }
	if (pread(fd, cd, cd_size, (off_t)cd_off) != (ssize_t)cd_size) {
		free(cd); close(fd); return nil;
	}

	NSString *foundBid = nil;
	size_t pos = 0;
	while (pos + 46 <= cd_size) {
		if (yukino_rd32(cd + pos) != 0x02014b50u) break;
		uint16_t method = yukino_rd16(cd + pos + 10);
		uint32_t comp_sz = yukino_rd32(cd + pos + 20);
		uint32_t uncomp_sz = yukino_rd32(cd + pos + 24);
		uint16_t nlen = yukino_rd16(cd + pos + 28);
		uint16_t elen = yukino_rd16(cd + pos + 30);
		uint16_t clen = yukino_rd16(cd + pos + 32);
		uint32_t lhoff = yukino_rd32(cd + pos + 42);
		if (pos + 46 + nlen > cd_size) break;
		const char *name = (const char *)(cd + pos + 46);

		/* Match Payload/<App>.app/Info.plist (exactly 2 slashes) */
		if (nlen > 23 && strncmp(name, "Payload/", 8) == 0 &&
		    memcmp(name + nlen - 15, ".app/Info.plist", 15) == 0) {
			int slashes = 0;
			for (uint16_t k = 0; k < nlen; k++) if (name[k] == '/') slashes++;
			if (slashes == 2 && comp_sz < 4 * 1024 * 1024 && uncomp_sz > 0 && uncomp_sz < 8 * 1024 * 1024) {
				uint8_t lh[30];
				if (pread(fd, lh, 30, (off_t)lhoff) == 30 && yukino_rd32(lh) == 0x04034b50u) {
					uint16_t ln = yukino_rd16(lh + 26);
					uint16_t le = yukino_rd16(lh + 28);
					off_t data_off = (off_t)lhoff + 30 + ln + le;
					uint8_t *cbuf = (uint8_t *)malloc(comp_sz);
					if (cbuf && pread(fd, cbuf, comp_sz, data_off) == (ssize_t)comp_sz) {
						NSData *plistData = nil;
						if (method == 0) {
							plistData = [NSData dataWithBytes:cbuf length:comp_sz];
						} else if (method == 8) {
							uint8_t *ubuf = (uint8_t *)malloc(uncomp_sz);
							if (ubuf) {
								z_stream zs;
								memset(&zs, 0, sizeof(zs));
								zs.next_in = cbuf;
								zs.avail_in = comp_sz;
								zs.next_out = ubuf;
								zs.avail_out = uncomp_sz;
								if (inflateInit2(&zs, -MAX_WBITS) == Z_OK) {
									int irc = inflate(&zs, Z_FINISH);
									inflateEnd(&zs);
									if (irc == Z_STREAM_END || zs.total_out > 0) {
										plistData = [NSData dataWithBytes:ubuf length:zs.total_out];
									}
								}
								free(ubuf);
							}
						}
						if (plistData.length > 0) {
							id pl = [NSPropertyListSerialization propertyListWithData:plistData options:0 format:NULL error:nil];
							if ([pl isKindOfClass:[NSDictionary class]]) {
								id bid = ((NSDictionary *)pl)[@"CFBundleIdentifier"];
								if ([bid isKindOfClass:[NSString class]] && [(NSString *)bid length] > 0) {
									foundBid = (NSString *)bid;
								}
							}
						}
					}
					free(cbuf);
				}
				if (foundBid) break;
			}
		}
		pos += 46 + nlen + elen + clen;
	}
	free(cd);
	close(fd);
	return foundBid;
}

static NSString *
yukino_ipad_lan_ip(void)
{
	struct ifaddrs *ifaddr = NULL;
	if (getifaddrs(&ifaddr) != 0) return @"0.0.0.0";
	NSString *best = nil;
	for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
		if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
		if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
		char buf[INET_ADDRSTRLEN] = "";
		struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
		if (!inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) continue;
		NSString *ip = [NSString stringWithUTF8String:buf];
		if (strncmp(ifa->ifa_name, "en0", 3) == 0) { best = ip; break; }
		if (!best) best = ip;
	}
	freeifaddrs(ifaddr);
	return best ?: @"0.0.0.0";
}

static void
yukino_ipad_send_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	while (len > 0) {
		ssize_t w = send(fd, p, len, 0);
		if (w <= 0) {
			if (w < 0 && errno == EINTR) continue;
			break;
		}
		p += w;
		len -= (size_t)w;
	}
}

static void
yukino_ipad_send_http(int fd, int code, const char *reason, const char *ct, const char *body, size_t blen)
{
	char hdr[512];
	int n = snprintf(hdr, sizeof(hdr),
	    "HTTP/1.1 %d %s\r\n"
	    "Content-Type: %s\r\n"
	    "Content-Length: %zu\r\n"
	    "Access-Control-Allow-Origin: *\r\n"
	    "Connection: close\r\n\r\n",
	    code, reason, ct, blen);
	if (n > 0) yukino_ipad_send_all(fd, hdr, (size_t)n);
	if (body && blen > 0) yukino_ipad_send_all(fd, body, blen);
}

static void
yukino_ipad_send_json(int fd, int code, NSDictionary *obj)
{
	NSData *d = [NSJSONSerialization dataWithJSONObject:obj options:0 error:nil];
	if (!d) {
		const char *fb = "{\"ok\":false,\"error\":\"json_encode_failed\"}";
		yukino_ipad_send_http(fd, 500, "Error", "application/json; charset=utf-8", fb, strlen(fb));
		return;
	}
	yukino_ipad_send_http(fd, code, (code == 200 ? "OK" : "Error"),
	    "application/json; charset=utf-8", (const char *)d.bytes, d.length);
}

static const char kYukinoIpadWebUI[] =
"<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Chopin iOS 16 IPA 直装器</title>"
"<style>"
"body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;background:#0f172a;color:#e2e8f0;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding:16px;box-sizing:border-box}"
".card{background:#1e293b;border:1px solid #334155;border-radius:16px;padding:28px;max-width:480px;width:100%;box-shadow:0 20px 50px rgba(0,0,0,.4)}"
"h1{margin:0 0 8px;font-size:22px;color:#38bdf8}p.sub{margin:0 0 20px;color:#94a3b8;font-size:14px}"
".drop{border:2px dashed #475569;border-radius:12px;padding:36px 20px;text-align:center;cursor:pointer;transition:.2s}"
".drop.over,.drop:hover{border-color:#38bdf8;background:rgba(56,189,248,.08)}"
"input[type=file]{display:none}"
".btn{display:inline-block;margin-top:12px;padding:10px 20px;background:#0284c7;color:#fff;border:none;border-radius:8px;font-size:15px;cursor:pointer}"
".bar-wrap{margin-top:20px;background:#0f172a;border-radius:8px;height:14px;overflow:hidden;display:none}"
".bar{height:100%;width:0%;background:linear-gradient(90deg,#38bdf8,#22c55e);transition:width .15s}"
"#log{margin-top:16px;padding:12px;background:#0f172a;border-radius:8px;font-family:monospace;font-size:13px;white-space:pre-wrap;word-break:break-all;min-height:48px;color:#cbd5e1}"
"</style></head><body><div class='card'>"
"<h1>Chopin iOS 16 IPA 直装器</h1>"
"<p class='sub'>选择或拖入已砸壳的 .ipa 文件（如高德地图），通过局域网 Wi-Fi 直接安装到手机桌面。</p>"
"<div class='drop' id='drop'><div>点击选择 .ipa 文件，或直接拖拽到此处</div>"
"<button class='btn' type='button'>选择 .ipa 文件</button>"
"<input type='file' id='file' accept='.ipa,application/octet-stream'></div>"
"<div class='bar-wrap' id='bw'><div class='bar' id='bar'></div></div>"
"<div id='log'>就绪。等待选择 .ipa 文件...</div>"
"</div><script>"
"const drop=document.getElementById('drop'),fi=document.getElementById('file'),bw=document.getElementById('bw'),bar=document.getElementById('bar'),log=document.getElementById('log');"
"drop.onclick=()=>fi.click();"
"drop.ondragover=e=>{e.preventDefault();drop.classList.add('over')};"
"drop.ondragleave=()=>drop.classList.remove('over');"
"drop.ondrop=e=>{e.preventDefault();drop.classList.remove('over');if(e.dataTransfer.files.length)upload(e.dataTransfer.files[0]);};"
"fi.onchange=()=>{if(fi.files.length)upload(fi.files[0]);};"
"function upload(f){"
"  bw.style.display='block';bar.style.width='0%';"
"  log.textContent='正在上传: '+f.name+' ('+(f.size/1048576).toFixed(1)+' MB)...';"
"  const xhr=new XMLHttpRequest();xhr.open('POST','/install',true);"
"  xhr.upload.onprogress=e=>{if(e.lengthComputable){const p=Math.round(e.loaded*100/e.total);bar.style.width=p+'%';"
"    if(p<100)log.textContent='上传中: '+p+'% ('+(e.loaded/1048576).toFixed(1)+' / '+(e.total/1048576).toFixed(1)+' MB)';"
"    else log.textContent='上传完成，正在调用系统安装到桌面（请稍候 10~30 秒）...';}};"
"  xhr.onload=()=>{try{const r=JSON.parse(xhr.responseText);log.textContent=r.ok?('✅ 安装成功！请查看手机桌面。\\n'+JSON.stringify(r,null,2)):('❌ 安装失败: '+(r.error||xhr.responseText));}catch(e){log.textContent=xhr.responseText;}};"
"  xhr.onerror=()=>{log.textContent='❌ 网络中断，请确认手机与电脑在同一 Wi-Fi';};"
"  xhr.send(f);"
"}"
"</script></body></html>";

static NSString *
yukino_ipad_find_installed_app(NSString *bundleId)
{
	NSString *root = @"/private/var/containers/Bundle/Application";
	NSFileManager *fm = [NSFileManager defaultManager];
	NSArray *uuids = [fm contentsOfDirectoryAtPath:root error:nil];
	for (NSString *u in uuids) {
		NSString *udir = [root stringByAppendingPathComponent:u];
		NSArray *items = [fm contentsOfDirectoryAtPath:udir error:nil];
		for (NSString *it in items) {
			if (![it hasSuffix:@".app"]) continue;
			NSString *appPath = [udir stringByAppendingPathComponent:it];
			NSString *infoPath = [appPath stringByAppendingPathComponent:@"Info.plist"];
			NSDictionary *pl = [NSDictionary dictionaryWithContentsOfFile:infoPath];
			if ([pl isKindOfClass:[NSDictionary class]] &&
			    [pl[@"CFBundleIdentifier"] isEqualToString:bundleId]) {
				return appPath;
			}
		}
	}
	return nil;
}

static NSDictionary *
yukino_ipad_resign_bundle(NSString *bundleId)
{
	NSString *appPath = yukino_ipad_find_installed_app(bundleId);
	if (appPath.length == 0) {
		return @{ @"ok": @NO, @"error": @"App bundle not found in /private/var/containers/Bundle/Application" };
	}
	extern char **environ;
	char *argv[] = { (char *)"/usr/libexec/redwood_fpdec", (char *)"--resign-only", (char *)appPath.UTF8String, NULL };
	pid_t pid = -1;
	int rc = posix_spawn(&pid, "/usr/libexec/redwood_fpdec", NULL, NULL, argv, environ);
	if (rc != 0 || pid <= 0) {
		return @{ @"ok": @NO, @"error": [NSString stringWithFormat:@"posix_spawn fpdec failed rc=%d", rc] };
	}
	int status = 0;
	waitpid(pid, &status, 0);
	fprintf(stderr, "[yukino_ipad] resigned %s (%s) status=0x%x\n", bundleId.UTF8String, appPath.UTF8String, status);

	/* Link embedded Frameworks/*.framework and *.dylib into /usr/lib/swift so dyld
	 * finds them even when kernel CS_PLATFORM_BINARY restricts @rpath expansion. */
	int linked = 0;
	NSString *fwDir = [appPath stringByAppendingPathComponent:@"Frameworks"];
	NSArray *fws = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:fwDir error:nil];
	if (fws.count > 0) {
		mkdir("/usr/lib/swift", 0755);
		for (NSString *fn in fws) {
			if (![fn hasSuffix:@".framework"] && ![fn hasSuffix:@".dylib"]) continue;
			NSString *src = [fwDir stringByAppendingPathComponent:fn];
			NSString *dst = [@"/usr/lib/swift" stringByAppendingPathComponent:fn];
			unlink(dst.UTF8String);
			if (symlink(src.UTF8String, dst.UTF8String) == 0) {
				linked++;
			}
		}
	}
	fprintf(stderr, "[yukino_ipad] linked %d frameworks into /usr/lib/swift\n", linked);

	return @{
		@"ok": @(WIFEXITED(status) && WEXITSTATUS(status) == 0),
		@"bundleId": bundleId,
		@"appPath": appPath,
		@"linked_frameworks": @(linked),
		@"status": @(status),
	};
}

static NSDictionary *
yukino_ipad_diag_bundle(NSString *bundleId)
{
	NSString *appPath = yukino_ipad_find_installed_app(bundleId);
	if (appPath.length == 0) {
		return @{ @"ok": @NO, @"error": @"App bundle not found" };
	}
	NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:[appPath stringByAppendingPathComponent:@"Info.plist"]];
	NSString *exeName = [info[@"CFBundleExecutable"] isKindOfClass:[NSString class]] ? info[@"CFBundleExecutable"] : @"";
	NSString *exePath = [appPath stringByAppendingPathComponent:exeName];

	struct stat st;
	BOOL exists = (stat(exePath.UTF8String, &st) == 0);
	uint32_t magic = 0, cryptid = 0xFFFFFFFFu, cs_off = 0, cs_sz = 0;
	if (exists) {
		int fd = open(exePath.UTF8String, O_RDONLY);
		if (fd >= 0) {
			uint8_t hdr[16384];
			ssize_t r = read(fd, hdr, sizeof(hdr));
			close(fd);
			if (r >= 32) {
				magic = yukino_rd32(hdr);
				uint32_t ncmds = yukino_rd32(hdr + 16);
				size_t off = 32;
				for (uint32_t i = 0; i < ncmds && off + 8 <= (size_t)r; i++) {
					uint32_t cmd = yukino_rd32(hdr + off);
					uint32_t csz = yukino_rd32(hdr + off + 4);
					if (csz < 8 || off + csz > (size_t)r) break;
					if (cmd == 0x2Cu && csz >= 24) { /* LC_ENCRYPTION_INFO_64 */
						cryptid = yukino_rd32(hdr + off + 16);
					} else if (cmd == 0x1Du && csz >= 16) { /* LC_CODE_SIGNATURE */
						cs_off = yukino_rd32(hdr + off + 8);
						cs_sz = yukino_rd32(hdr + off + 12);
					}
					off += csz;
				}
			}
		}
	}

	/* Try spawning executable briefly to capture dyld / execve / signal error */
	int spawn_rc = -1, wait_status = -1, killed = 0;
	NSString *runOut = @"";
	if (exists) {
		const char *logp = "/tmp/yukino_diag_run.log";
		unlink(logp);
		posix_spawn_file_actions_t fa;
		posix_spawn_file_actions_init(&fa);
		posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
		posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, logp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, logp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		extern char **environ;
		char *argv[] = { (char *)exePath.UTF8String, NULL };
		pid_t pid = -1;
		spawn_rc = posix_spawn(&pid, exePath.UTF8String, &fa, NULL, argv, environ);
		posix_spawn_file_actions_destroy(&fa);
		if (spawn_rc == 0 && pid > 0) {
			for (int i = 0; i < 20; i++) {
				pid_t w = waitpid(pid, &wait_status, WNOHANG);
				if (w == pid) break;
				usleep(100000);
				if (i == 19) { kill(pid, SIGKILL); waitpid(pid, &wait_status, 0); killed = 1; }
			}
		}
		NSData *ld = [NSData dataWithContentsOfFile:@(logp)];
		if (ld.length > 0) {
			NSUInteger take = (ld.length > 4096) ? 4096 : ld.length;
			runOut = [[NSString alloc] initWithBytes:ld.bytes length:take encoding:NSUTF8StringEncoding] ?: @"(non-utf8)";
		}
	}

	/* Also list newest crash files mentioning exeName */
	NSMutableArray *crashes = [NSMutableArray array];
	NSString *crDir = @"/private/var/mobile/Library/Logs/CrashReporter";
	NSArray *files = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:crDir error:nil];
	for (NSString *fn in files) {
		if (exeName.length > 0 && [fn rangeOfString:exeName options:NSCaseInsensitiveSearch].location != NSNotFound) {
			[crashes addObject:fn];
		}
	}

	return @{
		@"ok": @YES,
		@"appPath": appPath,
		@"exePath": exePath,
		@"exists": @(exists),
		@"size": exists ? @(st.st_size) : @0,
		@"mode": exists ? [NSString stringWithFormat:@"0%o", (unsigned)(st.st_mode & 07777)] : @"",
		@"uid": exists ? @(st.st_uid) : @(-1),
		@"magic": [NSString stringWithFormat:@"0x%08x", magic],
		@"cryptid": @(cryptid),
		@"cs_off": @(cs_off),
		@"cs_sz": @(cs_sz),
		@"spawn_rc": @(spawn_rc),
		@"spawn_err": (spawn_rc > 0) ? [NSString stringWithUTF8String:strerror(spawn_rc)] : @"",
		@"wait_status": [NSString stringWithFormat:@"0x%x", wait_status],
		@"killed_after_2s": @(killed),
		@"run_out": runOut,
		@"crashes": crashes,
	};
}

static NSDictionary *
yukino_ipad_do_install(NSString *ipaPath)
{
	@autoreleasepool {
		(void)dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
		(void)dlopen("/System/Library/PrivateFrameworks/MobileInstallation.framework/MobileInstallation", RTLD_NOW);

		Class wsCls = objc_getClass("LSApplicationWorkspace");
		if (!wsCls) return @{ @"ok": @NO, @"error": @"LSApplicationWorkspace class not found" };
		id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsCls, sel_registerName("defaultWorkspace"));
		if (!ws) return @{ @"ok": @NO, @"error": @"defaultWorkspace returned nil" };
		SEL instSel = sel_registerName("installApplication:withOptions:error:");
		if (![ws respondsToSelector:instSel]) {
			return @{ @"ok": @NO, @"error": @"installApplication:withOptions:error: unavailable" };
		}

		NSString *bundleId = yukino_ipa_extract_bundle_id(ipaPath.UTF8String);
		if (bundleId.length == 0) {
			return @{ @"ok": @NO, @"error": @"无法从 .ipa 中解析 Payload/*.app/Info.plist 的 CFBundleIdentifier" };
		}
		fprintf(stderr, "[yukino_ipad] parsed CFBundleIdentifier=%s\n", bundleId.UTF8String);

		NSURL *url = [NSURL fileURLWithPath:ipaPath];
		NSArray *pkgTypes = @[ @"Customer", @"Developer" ];
		NSMutableArray *errors = [NSMutableArray array];
		for (NSString *pt in pkgTypes) {
			if (access(ipaPath.UTF8String, R_OK) != 0) {
				[errors addObject:[NSString stringWithFormat:@"[%@] skipped (file consumed by previous attempt)", pt]];
				break;
			}
			NSError *err = nil;
			NSDictionary *opts = @{
				@"CFBundleIdentifier": bundleId,
				@"PackageType": pt,
				@"UserInitiated": @YES,
			};
			fprintf(stderr, "[yukino_ipad] installing (%s) bid=%s path=%s\n",
			    pt.UTF8String, bundleId.UTF8String, ipaPath.UTF8String);
			BOOL ok = ((BOOL (*)(id, SEL, id, id, NSError *__autoreleasing *))objc_msgSend)(
			    ws, instSel, url, opts, &err);
			if (ok) {
				fprintf(stderr, "[yukino_ipad] install OK (%s) bid=%s, running ad-hoc resign...\n", pt.UTF8String, bundleId.UTF8String);
				NSDictionary *rs = yukino_ipad_resign_bundle(bundleId);
				return @{
					@"ok": @YES,
					@"bundleId": bundleId,
					@"packageType": pt,
					@"resign": rs ?: @{},
					@"message": @"安装并重签成功，请查看手机桌面直接打开",
				};
			}
			NSString *ed = err ? err.description : @"(nil)";
			[errors addObject:[NSString stringWithFormat:@"[%@] %@", pt, ed]];
			fprintf(stderr, "[yukino_ipad] install fail (%s): %s\n", pt.UTF8String, ed.UTF8String);
		}
		return @{
			@"ok": @NO,
			@"bundleId": bundleId,
			@"error": [errors componentsJoinedByString:@"\n\n"],
		};
	}
}

static void
yukino_ipad_handle_client(int cfd)
{
	@autoreleasepool {
		struct timeval tv;
		tv.tv_sec = 60;
		tv.tv_usec = 0;
		setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

		char hbuf[8192];
		size_t hlen = 0;
		char *hend = NULL;
		while (hlen < sizeof(hbuf) - 1) {
			ssize_t r = recv(cfd, hbuf + hlen, sizeof(hbuf) - 1 - hlen, 0);
			if (r <= 0) break;
			hlen += (size_t)r;
			hbuf[hlen] = '\0';
			hend = strstr(hbuf, "\r\n\r\n");
			if (hend) break;
		}
		if (!hend) { close(cfd); return; }

		char method[16] = "", path[256] = "";
		if (sscanf(hbuf, "%15s %255s", method, path) != 2) { close(cfd); return; }

		if (strcmp(method, "OPTIONS") == 0) {
			yukino_ipad_send_http(cfd, 200, "OK", "text/plain", "", 0);
			close(cfd);
			return;
		}
		if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
			yukino_ipad_send_http(cfd, 200, "OK", "text/html; charset=utf-8",
			    kYukinoIpadWebUI, sizeof(kYukinoIpadWebUI) - 1);
			close(cfd);
			return;
		}
		if (strcmp(method, "GET") == 0 && strcmp(path, "/status") == 0) {
			yukino_ipad_send_json(cfd, 200, @{
				@"ok": @YES,
				@"service": @"yukino_ipad",
				@"ip": yukino_ipad_lan_ip(),
				@"port": @(YUKINO_IPAD_PORT),
			});
			close(cfd);
			return;
		}
		if (strcmp(method, "GET") == 0 && strncmp(path, "/resign?bid=", 12) == 0) {
			NSString *bid = [NSString stringWithUTF8String:path + 12];
			NSDictionary *rs = yukino_ipad_resign_bundle(bid);
			yukino_ipad_send_json(cfd, [rs[@"ok"] boolValue] ? 200 : 500, rs);
			close(cfd);
			return;
		}
		if (strcmp(method, "GET") == 0 && strncmp(path, "/diag?bid=", 10) == 0) {
			NSString *bid = [NSString stringWithUTF8String:path + 10];
			NSDictionary *dg = yukino_ipad_diag_bundle(bid);
			yukino_ipad_send_json(cfd, 200, dg);
			close(cfd);
			return;
		}
		if (strcmp(method, "GET") == 0 && strncmp(path, "/launch?bid=", 12) == 0) {
			NSString *bid = [NSString stringWithUTF8String:path + 12];
			(void)dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW);
			Class fbsCls = objc_getClass("FBSOpenApplicationService");
			id svc = fbsCls ? ((id (*)(id, SEL))objc_msgSend)((id)fbsCls, sel_registerName("serviceWithDefaultShellEndpoint")) : nil;
			if (svc) {
				__block BOOL done = NO;
				__block BOOL ok = NO;
				__block NSString *errStr = @"";
				__block int pid = 0;
				dispatch_semaphore_t sem = dispatch_semaphore_create(0);
				void (^cb)(id, NSError *) = ^(id proc, NSError *err) {
					ok = (err == nil);
					if (err) errStr = err.description ?: @"unknown";
					if (proc && [proc respondsToSelector:sel_registerName("pid")]) {
						pid = ((int (*)(id, SEL))objc_msgSend)(proc, sel_registerName("pid"));
					}
					done = YES;
					dispatch_semaphore_signal(sem);
				};
				((void (*)(id, SEL, id, id, id))objc_msgSend)(
				    svc, sel_registerName("openApplication:withOptions:completion:"), bid, nil, cb);
				dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 8LL * NSEC_PER_SEC));
				yukino_ipad_send_json(cfd, 200, @{
					@"ok": @(ok),
					@"done": @(done),
					@"pid": @(pid),
					@"bundleId": bid,
					@"error": errStr,
				});
			} else {
				yukino_ipad_send_json(cfd, 500, @{ @"ok": @NO, @"error": @"FBSOpenApplicationService unavailable" });
			}
			close(cfd);
			return;
		}
		if (strcmp(method, "POST") == 0 && strncmp(path, "/install", 8) == 0) {
			long long clen = -1;
			char *cl = strcasestr(hbuf, "\r\nContent-Length:");
			if (cl) clen = atoll(cl + 17);
			if (clen <= 0 || clen > 2LL * 1024 * 1024 * 1024) {
				yukino_ipad_send_json(cfd, 400, @{ @"ok": @NO, @"error": @"Invalid Content-Length" });
				close(cfd);
				return;
			}
			if (strcasestr(hbuf, "Expect: 100-continue") != NULL) {
				const char *cont = "HTTP/1.1 100 Continue\r\n\r\n";
				yukino_ipad_send_all(cfd, cont, strlen(cont));
			}
			mkdir("/private/var/mobile/Media", 0755);
			mkdir(YUKINO_STAGING_DIR, 0777);
			chmod(YUKINO_STAGING_DIR, 0777);
			chown(YUKINO_STAGING_DIR, 501, 501);
			unlink(YUKINO_UPLOAD_PATH);
			int outfd = open(YUKINO_UPLOAD_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (outfd < 0) {
				yukino_ipad_send_json(cfd, 500, @{ @"ok": @NO, @"error": @"Cannot open temp file" });
				close(cfd);
				return;
			}
			size_t body_off = (size_t)((hend + 4) - hbuf);
			long long written = 0;
			if (hlen > body_off) {
				size_t init_n = hlen - body_off;
				if ((long long)init_n > clen) init_n = (size_t)clen;
				if (write(outfd, hbuf + body_off, init_n) != (ssize_t)init_n) {
					close(outfd);
					yukino_ipad_send_json(cfd, 500, @{ @"ok": @NO, @"error": @"Disk write failed" });
					close(cfd);
					return;
				}
				written += (long long)init_n;
			}
			uint8_t *buf = (uint8_t *)malloc(65536);
			bool io_ok = (buf != NULL);
			while (io_ok && written < clen) {
				size_t want = (size_t)((clen - written > 65536) ? 65536 : (clen - written));
				ssize_t r = recv(cfd, buf, want, 0);
				if (r <= 0) {
					if (r < 0 && errno == EINTR) continue;
					io_ok = false;
					break;
				}
				ssize_t w = write(outfd, buf, (size_t)r);
				if (w != r) { io_ok = false; break; }
				written += w;
			}
			free(buf);
			close(outfd);
			if (!io_ok || written != clen) {
				unlink(YUKINO_UPLOAD_PATH);
				yukino_ipad_send_json(cfd, 400, @{
					@"ok": @NO,
					@"error": [NSString stringWithFormat:@"Upload incomplete (%lld/%lld)", written, clen],
				});
				close(cfd);
				return;
			}
			chmod(YUKINO_UPLOAD_PATH, 0644);
			chown(YUKINO_UPLOAD_PATH, 501, 501);
			fprintf(stderr, "[yukino_ipad] received IPA %lld bytes\n", written);
			NSDictionary *res = yukino_ipad_do_install(@YUKINO_UPLOAD_PATH);
			unlink(YUKINO_UPLOAD_PATH);
			yukino_ipad_send_json(cfd, [res[@"ok"] boolValue] ? 200 : 500, res);
			close(cfd);
			return;
		}
		yukino_ipad_send_http(cfd, 404, "Not Found", "text/plain", "Not Found", 9);
		close(cfd);
	}
}

static void *
yukino_ipad_server_thread(void *arg)
{
	(void)arg;
	int sfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sfd < 0) {
		fprintf(stderr, "[yukino_ipad] socket failed: %s\n", strerror(errno));
		return NULL;
	}
	int one = 1;
	setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_ANY);
	sin.sin_port = htons(YUKINO_IPAD_PORT);
	if (bind(sfd, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(sfd, 16) != 0) {
		fprintf(stderr, "[yukino_ipad] bind/listen(:%d) failed: %s\n", YUKINO_IPAD_PORT, strerror(errno));
		close(sfd);
		return NULL;
	}
	fprintf(stderr, "[yukino_ipad] listening on 0.0.0.0:%d\n", YUKINO_IPAD_PORT);
	for (;;) {
		int cfd = accept(sfd, NULL, NULL);
		if (cfd < 0) {
			if (errno == EINTR) continue;
			usleep(50000);
			continue;
		}
		yukino_ipad_handle_client(cfd);
	}
	return NULL;
}

static void
yukino_start_ipad_thread(void)
{
	pthread_t tid;
	if (pthread_create(&tid, NULL, yukino_ipad_server_thread, NULL) == 0) {
		pthread_detach(tid);
	}
}
