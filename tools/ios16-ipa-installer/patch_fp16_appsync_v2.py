#!/usr/bin/env python3
"""Safe MRC AppSync hook for inject_fp26.c (installd only):
- Proper retain/autorelease under non-ARC C
- Exact ivar width check via ivar_getTypeEncoding (never corrupt adjacent ivars)
- Hooks MIExecutableBundle codeSigningInfoByValidatingResources:... and MIInstallableBundle _validateBundle:...
"""
import os

fp_src = "/root/yx/store16_stage/fp_src/inject_fp26.c"
bak = fp_src + ".bak_pre_appsync"
assert os.path.exists(bak), "Missing clean backup " + bak
txt = open(bak, "r", encoding="utf-8", errors="ignore").read()

hook_fn = r'''
static void
rw_fp_set_obj_ivar(id obj, Class cls, const char *name, id val)
{
    if (obj == nil || cls == Nil || name == NULL) return;
    Ivar iv = class_getInstanceVariable(cls, name);
    if (iv == NULL) return;
    if (val != nil) {
        ((id (*)(id, SEL))objc_msgSend)(val, sel_registerName("retain"));
    }
    object_setIvar(obj, iv, val);
}

static void
rw_fp_set_int_ivar(id obj, Class cls, const char *name, uint64_t val)
{
    if (obj == nil || cls == Nil || name == NULL) return;
    Ivar iv = class_getInstanceVariable(cls, name);
    if (iv == NULL) return;
    const char *enc = ivar_getTypeEncoding(iv);
    char *ptr = (char *)(void *)obj + ivar_getOffset(iv);
    if (enc == NULL) return;
    char c = enc[0];
    if (c == 'Q' || c == 'q' || c == 'L' || c == 'l') {
        *(uint64_t *)ptr = val;
    } else if (c == 'I' || c == 'i') {
        *(uint32_t *)ptr = (uint32_t)val;
    } else if (c == 'S' || c == 's') {
        *(uint16_t *)ptr = (uint16_t)val;
    } else if (c == 'C' || c == 'c' || c == 'B') {
        *(uint8_t *)ptr = (uint8_t)val;
    }
}

/* Returns an autoreleased (+0) MICodeSigningInfo */
static id
rw_fp_make_fake_codesign_info(id bundle)
{
    Class infoCls = objc_getClass("MICodeSigningInfo");
    if (infoCls == Nil) return nil;
    id info = ((id (*)(id, SEL))objc_msgSend)((id)infoCls, sel_registerName("alloc"));
    if (info != nil) {
        info = ((id (*)(id, SEL))objc_msgSend)(info, sel_registerName("init"));
    }
    if (info == nil) return nil;
    id bid = nil;
    SEL idSel = sel_registerName("identifier");
    if (bundle != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(bundle, sel_registerName("respondsToSelector:"), idSel)) {
        bid = ((id (*)(id, SEL))objc_msgSend)(bundle, idSel);
    }
    Class nsStr = objc_getClass("NSString");
    Class nsDict = objc_getClass("NSDictionary");
    Class nsMutDict = objc_getClass("NSMutableDictionary");
    Class nsNum = objc_getClass("NSNumber");
    SEL strSel = sel_registerName("stringWithUTF8String:");
    id signerId = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "Apple iPhone OS Application Signing");
    id signerOrg = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "Apple Inc.");
    id teamId = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "YUKINO0001");
    id sigVer = ((id (*)(id, SEL, unsigned int))objc_msgSend)((id)nsNum, sel_registerName("numberWithUnsignedInt:"), 0x20400u);

    id entDict = ((id (*)(id, SEL))objc_msgSend)((id)nsMutDict, sel_registerName("dictionary"));
    SEL setObjKey = sel_registerName("setObject:forKey:");
    if (entDict != nil) {
        id kTeam = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "com.apple.developer.team-identifier");
        ((void (*)(id, SEL, id, id))objc_msgSend)(entDict, setObjKey, teamId, kTeam);
        id kTask = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "get-task-allow");
        id vTrue = ((id (*)(id, SEL, BOOL))objc_msgSend)((id)nsNum, sel_registerName("numberWithBool:"), YES);
        ((void (*)(id, SEL, id, id))objc_msgSend)(entDict, setObjKey, vTrue, kTask);
        if (bid != nil) {
            const char *bidC = ((const char *(*)(id, SEL))objc_msgSend)(bid, sel_registerName("UTF8String"));
            if (bidC != NULL && bidC[0] != '\0') {
                char appIdBuf[256];
                snprintf(appIdBuf, sizeof(appIdBuf), "YUKINO0001.%s", bidC);
                id appId = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, appIdBuf);
                id kAppId = ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsStr, strSel, "application-identifier");
                ((void (*)(id, SEL, id, id))objc_msgSend)(entDict, setObjKey, appId, kAppId);
            }
        }
    } else {
        entDict = ((id (*)(id, SEL))objc_msgSend)((id)nsDict, sel_registerName("dictionary"));
    }

    rw_fp_set_obj_ivar(info, infoCls, "_signerIdentity", signerId);
    rw_fp_set_obj_ivar(info, infoCls, "_signerOrganization", signerOrg);
    if (bid != nil) rw_fp_set_obj_ivar(info, infoCls, "_codeInfoIdentifier", bid);
    rw_fp_set_obj_ivar(info, infoCls, "_teamIdentifier", teamId);
    rw_fp_set_obj_ivar(info, infoCls, "_entitlements", entDict);
    rw_fp_set_obj_ivar(info, infoCls, "_signatureVersion", sigVer);
    rw_fp_set_int_ivar(info, infoCls, "_codeSignerType", 2ULL);
    rw_fp_set_int_ivar(info, infoCls, "_profileValidationType", 0ULL);
    rw_fp_set_int_ivar(info, infoCls, "_signingInfoSource", 1ULL);

    return ((id (*)(id, SEL))objc_msgSend)(info, sel_registerName("autorelease"));
}

typedef id (*rw_fp_mi_codesign_fn)(id self, SEL _cmd, BOOL validateRes, BOOL onlineAuth,
    BOOL ignoreCache, BOOL checkTrustCache, BOOL skipProfile, id *err);
static rw_fp_mi_codesign_fn g_orig_mi_codesign = NULL;
static int g_mi_codesign_hooked = 0;

static id
rw_fp_hook_mi_codesign(id self, SEL _cmd, BOOL validateRes, BOOL onlineAuth,
    BOOL ignoreCache, BOOL checkTrustCache, BOOL skipProfile, id *err)
{
    rw_fp_mi_codesign_fn orig = __atomic_load_n(&g_orig_mi_codesign, __ATOMIC_ACQUIRE);
    id localErr = nil;
    id res = orig ? orig(self, _cmd, validateRes, onlineAuth, ignoreCache, checkTrustCache, skipProfile, &localErr) : nil;
    if (res != nil) {
        if (err != NULL) *err = localErr;
        return res;
    }
    id info = rw_fp_make_fake_codesign_info(self);
    if (info != nil) {
        Class selfCls = object_getClass(self);
        rw_fp_set_obj_ivar(self, selfCls, "_codeSigningInfo", info);
        rw_fp_set_obj_ivar(self, selfCls, "_codeSigningInfoError", nil);
        rw_fp_set_int_ivar(self, selfCls, "_codeSignatureVerificationState", 2ULL);
        if (err != NULL) *err = nil;
        return info;
    }
    if (err != NULL) *err = localErr;
    return nil;
}

typedef id (*rw_fp_mi_validate_bundle_fn)(id self, SEL _cmd, id bundle, BOOL validateRes,
    BOOL onlineAuth, BOOL checkTrustCache, BOOL allowFree, BOOL skipProfile, id *err);
static rw_fp_mi_validate_bundle_fn g_orig_mi_validate_bundle = NULL;
static int g_mi_validate_bundle_hooked = 0;

static id
rw_fp_hook_mi_validate_bundle(id self, SEL _cmd, id bundle, BOOL validateRes,
    BOOL onlineAuth, BOOL checkTrustCache, BOOL allowFree, BOOL skipProfile, id *err)
{
    rw_fp_mi_validate_bundle_fn orig = __atomic_load_n(&g_orig_mi_validate_bundle, __ATOMIC_ACQUIRE);
    id localErr = nil;
    id res = orig ? orig(self, _cmd, bundle, validateRes, onlineAuth, checkTrustCache, allowFree, skipProfile, &localErr) : nil;
    if (res != nil) {
        if (err != NULL) *err = localErr;
        return res;
    }
    id info = rw_fp_make_fake_codesign_info(bundle);
    if (info != nil) {
        if (bundle != nil) {
            Class bCls = object_getClass(bundle);
            rw_fp_set_obj_ivar(bundle, bCls, "_codeSigningInfo", info);
            rw_fp_set_obj_ivar(bundle, bCls, "_codeSigningInfoError", nil);
            rw_fp_set_int_ivar(bundle, bCls, "_codeSignatureVerificationState", 2ULL);
        }
        rw_fp_set_obj_ivar(self, object_getClass(self), "_bundleSigningInfo", info);
        if (err != NULL) *err = nil;
        return info;
    }
    if (err != NULL) *err = localErr;
    return nil;
}
'''

anchor = "rw_fp_hook_mi_validate_sinf(id self, SEL _cmd, id *err)"
idx = txt.find(anchor)
assert idx > 0, "anchor not found"
fn_start = txt.rfind("static ", 0, idx)
txt = txt[:fn_start] + hook_fn + "\n" + txt[fn_start:]

install_anchor = 'if (rw_fp_mi_is_installd() && __atomic_load_n(&g_mi_validate_sinf_hooked, __ATOMIC_ACQUIRE) == 0) {'
install_code = '''if (rw_fp_mi_is_installd() && __atomic_load_n(&g_mi_codesign_hooked, __ATOMIC_ACQUIRE) == 0) {
        Class eb_cs = objc_getClass("MIExecutableBundle");
        SEL cs_sel = sel_registerName("codeSigningInfoByValidatingResources:performingOnlineAuthorization:ignoringCachedSigningInfo:checkingTrustCacheIfApplicable:skippingProfileIDValidation:error:");
        Method m_cs = (eb_cs != Nil) ? class_getInstanceMethod(eb_cs, cs_sel) : NULL;
        if (m_cs != NULL) {
            int expect_cs = 0;
            if (__atomic_compare_exchange_n(&g_mi_codesign_hooked, &expect_cs, 1, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                IMP prev_cs = method_getImplementation(m_cs);
                __atomic_store_n(&g_orig_mi_codesign, (rw_fp_mi_codesign_fn)prev_cs, __ATOMIC_RELEASE);
                (void)method_setImplementation(m_cs, (IMP)rw_fp_hook_mi_codesign);
            }
        }
    }
    if (rw_fp_mi_is_installd() && __atomic_load_n(&g_mi_validate_bundle_hooked, __ATOMIC_ACQUIRE) == 0) {
        Class ib_vb = objc_getClass("MIInstallableBundle");
        SEL vb_sel = sel_registerName("_validateBundle:validatingResources:performingOnlineAuthorization:checkingTrustCacheIfApplicable:allowingFreeProfileValidation:skippingProfileIDValidation:error:");
        Method m_vb = (ib_vb != Nil) ? class_getInstanceMethod(ib_vb, vb_sel) : NULL;
        if (m_vb != NULL) {
            int expect_vb = 0;
            if (__atomic_compare_exchange_n(&g_mi_validate_bundle_hooked, &expect_vb, 1, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                IMP prev_vb = method_getImplementation(m_vb);
                __atomic_store_n(&g_orig_mi_validate_bundle, (rw_fp_mi_validate_bundle_fn)prev_vb, __ATOMIC_RELEASE);
                (void)method_setImplementation(m_vb, (IMP)rw_fp_hook_mi_validate_bundle);
            }
        }
    }
    '''
assert install_anchor in txt, "install_anchor not found"
txt = txt.replace(install_anchor, install_code + install_anchor, 1)
open(fp_src, "w", encoding="utf-8").write(txt)
print("PATCH_FP16_APPSYNC_V3_OK")
