// cloud · read-only: what macOS says about a file in a File Provider folder (Proton Drive).
// Written by Claude (Anthropic), 19 nov 2026. Home mode gate P2, "cloud truth".
// It only reads URL resource values. It never opens the file for writing.
#include <stdio.h>
#include <CoreFoundation/CoreFoundation.h>
#include "cloud.h"

static int get_bool(CFURLRef u, CFStringRef key) {
	CFTypeRef v = NULL;
	CFErrorRef e = NULL;
	if (!CFURLCopyResourcePropertyForKey(u, key, &v, &e)) { if (e) CFRelease(e); return -2; }
	if (!v) return -1; // no value for this key
	int r = CFGetTypeID(v) == CFBooleanGetTypeID() ? CFBooleanGetValue((CFBooleanRef)v) : -1;
	CFRelease(v);
	return r;
}

static const char *txt(int v) { return v == 1 ? "yes" : v == 0 ? "no" : v == -1 ? "none" : "error"; }

int cloud_state(const char *path, int *uploaded) {
	CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
	if (!u) return -1;
	int ubi = get_bool(u, kCFURLIsUbiquitousItemKey);
	int up = get_bool(u, kCFURLUbiquitousItemIsUploadedKey);
	int uping = get_bool(u, kCFURLUbiquitousItemIsUploadingKey);
	int down = get_bool(u, kCFURLUbiquitousItemIsDownloadingKey);
	CFTypeRef err = NULL;
	CFErrorRef e = NULL;
	int has_err = CFURLCopyResourcePropertyForKey(u, kCFURLUbiquitousItemUploadingErrorKey, &err, &e) && err;
	if (err) CFRelease(err);
	if (e) CFRelease(e);
	CFRelease(u);
	printf("cloud    %s\n", path);
	printf("cloud    ubiquitous %s · uploaded %s · uploading %s · downloading %s · upload error %s\n",
		txt(ubi), txt(up), txt(uping), txt(down), has_err ? "yes" : "no");
	if (uploaded) *uploaded = up;
	return ubi == 1 ? 0 : 1;
}
