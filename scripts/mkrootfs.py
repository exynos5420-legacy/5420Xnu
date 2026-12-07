#!/usr/bin/env python3
"""mkrootfs.py: build everything the Galaxy Tab S 10.5 (chagallte) needs from the iPad2,2 iOS 9.3.5 IPSW.

  sudo -E python3 scripts/mkrootfs.py --ipsw iPad2,2_9.3.5_13G36_Restore.ipsw \
       [--stock-system system.img] [--jailbreak] [--touch-daemon]

Outputs (build/):
  fw/kernelcache.k94.935.macho, fw/DeviceTree.k94ap.bin   decrypted kernel + device tree (tools/mkxnu5420.py)
  fw/wifi.pack                                             BCM4354 firmware + NVRAM from the stock system.img
  rootfs-exy.raw                                           SYSTEM partition (HFSX, 1.9 GB)
  var-exy.raw                                              first 1 GiB of USERDATA (journaled HFSX /private/var)
  cdhash/*.cdhash                                          re-signed binaries for the kernel trust cache

Needs root (loop mounts), Linux hfsplus, mkfs.hfsplus (hfsprogs), xpwn's `dmg` and `hfsplus` tools (XPWN=dir or
PATH), python3-cryptography, numpy + Pillow (icon masks), simg2img + debugfs (Wi-Fi firmware). Build the GL bundle
(gpu/ios-gl/build.sh) and exytouchd (iosbin/build.sh) first: they are installed into the rootfs.

Every change against the stock rootfs is listed in apply_rootfs(); the reasons are in docs/DEVLOG.md.
"""
import argparse, glob, hashlib, os, plistlib, shutil, struct, subprocess, sys, tempfile, urllib.request, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

# iPad2,2 13G36 firmware keys (The Apple Wiki, Keys:Genoa 13G36 (iPad2,2))
ROOTFS_DMG = "058-49210-036.dmg"
ROOTFS_KEY = "1fa58e5f47ef40254e0163731169ccb723a8b52a16230e5f3ab426f9784b7846e1bf5737"
KC_NAME, KC_IV, KC_KEY = ("kernelcache.release.k94", "56d2464baa039e7255f59883a4976333",
                          "1f320c913017fa329c9766c72e059b856f3f2cb61a57375e9435b0fdf4d385c7")
DT_NAME, DT_IV, DT_KEY = ("Firmware/all_flash/all_flash.k94ap.production/DeviceTree.k94ap.img3",
                          "38b4b06c278f0ac8cd81ac78a2113949",
                          "1576a1db3a370c438f539407d0588fa5add05444ae995bd92cada72ade3517a2")
FREEZE_URL = "https://raw.githubusercontent.com/LukeZGD/Legacy-iOS-Kit/main/resources/jailbreak/freeze.tar.gz"
VAR_SIZE = 1 << 30


def run(*cmd, **kw):
    print("+", " ".join(str(c) for c in cmd))
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def xpwn(tool):
    d = os.environ.get("XPWN")
    if d:
        for sub in ("", "dmg", "hfs"):
            p = os.path.join(d, sub, tool)
            if os.path.isfile(p):
                return p
    p = shutil.which(tool)
    if not p:
        sys.exit(f"xpwn tool '{tool}' not found: set XPWN=<xpwn build dir> or put it on PATH")
    return p


def hfs_extract(img, path, out):
    """Decompressing extract (the rootfs is HFS-compressed: Linux hfsplus shows those files as 0 bytes)."""
    subprocess.run([xpwn("hfsplus"), img, "extract", path, out], check=True, stdout=subprocess.DEVNULL)
    if not os.path.exists(out):
        sys.exit(f"hfsplus extract failed for {path}")


class Mount:
    def __init__(self, img, rw=True):
        self.img, self.rw = img, rw
        self.dir = tempfile.mkdtemp(prefix="5420xnu-mnt-")

    def __enter__(self):
        run("mount", "-o", f"loop,force,{'rw' if self.rw else 'ro'}", "-t", "hfsplus", self.img, self.dir)
        return self.dir

    def __exit__(self, *a):
        run("sync")
        run("umount", self.dir)
        os.rmdir(self.dir)


def codesign(path, ident, ent=None):
    cmd = ["python3", os.path.join(ROOT, "tools/codesign.py"), path, "--ident", ident]
    if ent:
        cmd += ["--ent", ent]
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout.strip()


def macho_entitlements(path):
    d = open(path, "rb").read()
    nc = struct.unpack_from("<I", d, 16)[0]; o = 28
    while nc:
        cmd, sz = struct.unpack_from("<II", d, o)
        if cmd == 0x1D:
            off = struct.unpack_from("<I", d, o + 8)[0]
            cnt = struct.unpack_from(">I", d, off + 8)[0]
            for i in range(cnt):
                _, bo = struct.unpack_from(">II", d, off + 12 + i * 8)
                bm, bl = struct.unpack_from(">II", d, off + bo)
                if bm == 0xFADE7171:
                    return d[off + bo + 8:off + bo + bl]
        o += sz; nc -= 1
    return None


def thumb_patch(data, va, text_va, orig_hex, new_hex):
    off = va - text_va
    orig, new = bytes.fromhex(orig_hex), bytes.fromhex(new_hex)
    assert data[off:off + len(orig)] == orig, f"{va:#x}: {data[off:off + len(orig)].hex()} != {orig_hex}"
    data[off:off + len(new)] = new


# --- 1. firmware ------------------------------------------------------------------------------------------------
def extract_firmware(ipsw, fw):
    from extract_kc import img3_data, unpack_kernel
    os.makedirs(fw, exist_ok=True)
    with zipfile.ZipFile(ipsw) as z:
        kc = img3_data(z.read(KC_NAME), KC_IV, KC_KEY)
        open(os.path.join(fw, "kernelcache.k94.935.macho"), "wb").write(unpack_kernel(kc))
        open(os.path.join(fw, "DeviceTree.k94ap.bin"), "wb").write(img3_data(z.read(DT_NAME), DT_IV, DT_KEY))
        dmg = os.path.join(fw, ROOTFS_DMG)
        if not os.path.exists(dmg):
            with z.open(ROOTFS_DMG) as src, open(dmg, "wb") as dst:
                shutil.copyfileobj(src, dst, 1 << 24)
    raw = os.path.join(fw, "rootfs.k94.935.raw")
    if not os.path.exists(raw):
        run(xpwn("dmg"), "extract", dmg, raw, "-k", ROOTFS_KEY, stdout=subprocess.DEVNULL)
    return raw


def wifi_pack(stock_system, fw):
    """BCM4354 firmware + NVRAM from the stock Android system.img -> 'WFW0' pack for mkxnu --blob 0x59900000."""
    with tempfile.TemporaryDirectory(dir=BUILD) as t:      # 2.5 GB unsparsed: not in a tmpfs /tmp
        raw = os.path.join(t, "system.raw")
        run("simg2img", stock_system, raw)
        def dump(*names):   # first one present (chagallte: BCM4354 rev 1 = "a1" files; v1awifi: plain names)
            for name in names:
                out = os.path.join(t, name)
                subprocess.run(["debugfs", "-R", f"dump /etc/wifi/{name} {out}", raw],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                if os.path.exists(out) and os.path.getsize(out):
                    print("wifi:", name)
                    return open(out, "rb").read()
            sys.exit(f"none of {names} in the system image")
        fwb = dump("bcmdhd_sta.bin", "bcmdhd_sta.bin_4354_a1")
        nv = dump("nvram_net.txt_4354_a1", "nvram_net.txt")
    assert len(fwb) > 100000 and len(nv) > 100, "firmware/nvram missing in system.img"
    open(os.path.join(fw, "wifi.pack"), "wb").write(struct.pack("<4sIII", b"WFW0", len(fwb), len(nv), 0) + fwb + nv)
    print(f"wifi.pack: firmware {len(fwb)} bytes, nvram {len(nv)} bytes")


# --- 2. rootfs ----------------------------------------------------------------------------------------------------
def patched_launchd(raw, work, cdh):
    src = os.path.join(work, "launchd.orig")
    hfs_extract(raw, "/sbin/launchd", src)
    d = bytearray(open(src, "rb").read())
    # keybag boot task -> /usr/libexec/keybagX (exytouchd): keybagd --init reboots to recovery without a systembag
    k = d.find(b"<string>/usr/libexec/keybagd</string>")
    assert k > 0
    d[k + 8:k + 28] = b"/usr/libexec/keybagX"
    TEXT = 0x4000
    thumb_patch(d, 0xF5BC, TEXT, "11d1", "11e0")          # job "not allowed" -> run it anyway
    thumb_patch(d, 0x1BE84, TEXT, "00f0a280", "aff30080")  # job platform-binary assert -> nop.w
    thumb_patch(d, 0x23FE2, TEXT, "00f06681", "aff30080")  # boot task platform-binary assert -> nop.w
    out = os.path.join(work, "launchd")
    open(out, "wb").write(d)
    ent = os.path.join(work, "launchd.ent")
    open(ent, "wb").write(macho_entitlements(src))
    open(os.path.join(cdh, "launchd.cdhash"), "w").write(codesign(out, "com.apple.xpc.launchd", ent) + "\n")
    return out


def patched_wifid(raw, work, cdh):
    """configd never lists the shim's en0 in State:/Network/Interface: let wifid go on to the IOKit lookup."""
    src = os.path.join(work, "wifid.orig")
    hfs_extract(raw, "/usr/sbin/wifid", src)
    d = bytearray(open(src, "rb").read())
    thumb_patch(d, 0x4CFC6, 0x4000, "00f00281", "00f03c80")  # key missing      -> beq.w 0x4d042
    thumb_patch(d, 0x4D03E, 0x4000, "00f0c980", "00f00080")  # en0 not in list  -> beq.w 0x4d042
    out = os.path.join(work, "wifid")
    open(out, "wb").write(d)
    ent = os.path.join(work, "wifid.ent")
    open(ent, "wb").write(macho_entitlements(src))
    open(os.path.join(cdh, "wifid.cdhash"), "w").write(codesign(out, "com.apple.wifid", ent) + "\n")
    return out


def patched_installd(raw, work, cdh):
    """Jailbreak: installd validates /Applications apps with libmis and drops ad-hoc signed ones (Cydia) from the
    LaunchServices database. Always pass kMISValidationOptionAllowAdHocSigning = YES."""
    src = os.path.join(work, "installd.orig")
    hfs_extract(raw, "/usr/libexec/installd", src)
    d = bytearray(open(src, "rb").read())
    thumb_patch(d, 0x473C4, 0x4000, "5cf0e6ec", "0120 00bf".replace(" ", ""))  # [opts allowAdhocSigning] -> YES
    out = os.path.join(work, "installd")
    open(out, "wb").write(d)
    ent = os.path.join(work, "installd.ent")
    open(ent, "wb").write(macho_entitlements(src))
    open(os.path.join(cdh, "installd.cdhash"), "w").write(codesign(out, "com.apple.installd", ent) + "\n")
    return out


def thin_arm32(path):
    """Keep only the 32-bit ARM slice of a fat Mach-O. Cydia ships a signed armv6 slice next to an unsigned arm64
    one; libmis (installd) then reports "No code signature found" and Cydia never reaches LaunchServices."""
    d = open(path, "rb").read()
    if d[:4] != b"\xca\xfe\xba\xbe":
        return False
    import struct
    for i in range(struct.unpack_from(">I", d, 4)[0]):
        ct, _, off, sz, _ = struct.unpack_from(">IIIII", d, 8 + i * 20)
        if ct == 12:                                  # CPU_TYPE_ARM
            mode = os.stat(path).st_mode
            os.remove(path)
            open(path, "wb").write(d[off:off + sz])
            os.chmod(path, mode)
            return True
    return False


def install(src, dst, mode=0o755):
    if os.path.lexists(dst):
        os.remove(dst)                       # never overwrite in place: a decmpfs xattr would survive
    shutil.copy(src, dst)
    os.chmod(dst, mode)


def apply_rootfs(raw, img, work, cdh, args):
    shutil.copy(raw, img)
    launchd = patched_launchd(raw, work, cdh)
    wifid = patched_wifid(raw, work, cdh)
    bundle = os.path.join(BUILD, "ios-gl/Mali400GLDriverEX.bundle")
    exytouchd = os.path.join(BUILD, "iosbin/exytouchd")
    for p in (bundle, exytouchd):
        if not os.path.exists(p):
            sys.exit(f"{p} missing: build it first (gpu/ios-gl/build.sh, iosbin/build.sh)")
    with Mount(img) as m:
        # boot: md0 read-only root, journaled /var on md1 (the kernel's eMMC "md" devices)
        # (fstab and asl.conf are HFS-compressed on the stock rootfs: always remove + recreate, never edit in place)
        fstab = os.path.join(work, "fstab")
        open(fstab, "w").write("/dev/md0 / hfs ro 0 0\n/dev/md1 /private/var hfs rw,nosuid,nodev 0 0\n")
        install(fstab, os.path.join(m, "private/etc/fstab"), 0o644)
        install(launchd, os.path.join(m, "sbin/launchd"))
        # gone: Setup.app (activation), the IDS / cloud keychain proxies (crash-loop ~33k times on one CPU), fairplayd
        # (crash-loops without the A5 AES engine), and two update payloads (space)
        shutil.rmtree(os.path.join(m, "Applications/Setup.app"), ignore_errors=True)
        for p in ("System/Library/Frameworks/Security.framework/IDSKeychainSyncingProxy.bundle/IDSKeychainSyncingProxy",
                  "System/Library/LaunchDaemons/com.apple.security.CircleJoinRequested.plist",
                  "System/Library/LaunchDaemons/com.apple.security.cloudkeychainproxy.plist",
                  "System/Library/LaunchDaemons/com.apple.security.idskeychainsyncingproxy.plist",
                  "usr/standalone/update/ICE3.Release.bin", "usr/standalone/update/ramdisk/H4SURamDisk.dmg"):
            if os.path.lexists(os.path.join(m, p)):
                os.remove(os.path.join(m, p))
        os.makedirs(os.path.join(m, "System/Library/LaunchDaemons.disabled"), exist_ok=True)
        fp = os.path.join(m, "System/Library/LaunchDaemons/com.apple.fairplayd.A1.plist")
        if os.path.exists(fp):
            shutil.move(fp, os.path.join(m, "System/Library/LaunchDaemons.disabled/"))
        # logs on the console (the kernel RAM log cpu1mon reads)
        asl = os.path.join(work, "asl.conf")
        hfs_extract(raw, "/private/etc/asl.conf", asl)
        with open(asl, "a") as f:
            f.write("\n# chagallte port: mirror notice and above to the console\n> /dev/console format=bsd\n"
                    "? [<= Level notice] file /dev/console\n")
        install(asl, os.path.join(m, "private/etc/asl.conf"), 0o644)
        syslog = os.path.join(work, "syslog.conf")
        open(syslog, "w").write("*.notice\t/dev/console\n")
        install(syslog, os.path.join(m, "private/etc/syslog.conf"), 0o644)
        # GPU: the GL bundle under the name the iPad's GLEngine loads
        ext = os.path.join(m, "System/Library/Extensions/Mali400GLDriverEX.bundle")
        shutil.rmtree(ext, ignore_errors=True)
        shutil.copytree(bundle, ext)
        # touch + buttons: exytouchd, started as launchd's keybag boot task (keybagX)
        for name in ("exytouchd", "keybagX"):
            install(exytouchd, os.path.join(m, "usr/libexec", name))
        if args.touch_daemon:   # experimental: a second instance in the system domain (see DEVLOG "Touch daemon")
            install(exytouchd, os.path.join(m, "usr/libexec/ptpd"))
        install(wifid, os.path.join(m, "usr/sbin/wifid"))
        # icons: the iPad 2 ships 1x masks only; at scale 2 icons were cut off
        import mkmasks2x
        mi = os.path.join(m, "System/Library/PrivateFrameworks/MobileIcons.framework")
        out = os.path.join(work, "masks2x")
        mkmasks2x.main(mi, out)
        for f in os.listdir(out):
            install(os.path.join(out, f), os.path.join(mi, f), 0o644)
        if args.jailbreak:
            freeze = fetch_freeze(work)
            run("tar", "xzpf", freeze, "--numeric-owner", "-C", m, "--exclude=./private/var", "--exclude=./var",
                "--exclude=./tmp", "--exclude=./etc", "--exclude=./Library/Preferences")
            jb = os.path.join(work, "jbroot"); os.makedirs(jb)
            run("tar", "xzf", freeze, "-C", jb)
            from jbhash import collect
            open(os.path.join(cdh, "jailbreak.cdhash"), "w").write("\n".join(collect(jb)) + "\n")
            install(patched_installd(raw, work, cdh), os.path.join(m, "usr/libexec/installd"))
            thin_arm32(os.path.join(m, "Applications/Cydia.app/Cydia"))
        run("df", "-h", m)


def fetch_freeze(work):
    p = os.path.join(BUILD, "dl/freeze.tar.gz")
    if not os.path.exists(p):
        os.makedirs(os.path.dirname(p), exist_ok=True)
        print("downloading the Cydia bootstrap (Legacy-iOS-Kit freeze.tar.gz, 8 MB)")
        urllib.request.urlretrieve(FREEZE_URL, p)
    return p


# --- 3. /var --------------------------------------------------------------------------------------------------------
DISABLED = ["com.apple.BTServer", "com.apple.CommCenter", "com.apple.EscrowSecurityAlert", "com.apple.adid",
            "com.apple.aggregated", "com.apple.apsd", "com.apple.askpermissiond", "com.apple.assistant_service",
            "com.apple.assistantd", "com.apple.atc", "com.apple.awdd", "com.apple.backupd", "com.apple.bird",
            "com.apple.cloudd", "com.apple.coreduetd", "com.apple.datamigrator", "com.apple.duetexpertd",
            "com.apple.fairplayd.H1", "com.apple.familycircled", "com.apple.gamed", "com.apple.geod",
            "com.apple.hangtracerd", "com.apple.homed", "com.apple.iaptransportd", "com.apple.imagent",
            "com.apple.itunescloudd", "com.apple.itunesstored", "com.apple.locationd", "com.apple.lskdd",
            "com.apple.lskdmsed", "com.apple.misd", "com.apple.mobileactivationd", "com.apple.mobileassetd",
            "com.apple.passd", "com.apple.routined", "com.apple.searchd", "com.apple.sharingd", "com.apple.suggestd",
            "com.apple.symptomsd", "com.apple.telephonyutilities.callservicesd", "com.apple.usbptpd",
            "com.apple.voiced", "com.apple.wifiFirmwareLoader"]
MIGRATION = {"LastSystemVersion": "13G36", "LastBuildVersion": "13G36"}
WIFI_MAC = bytes.fromhex(os.environ.get("WIFI_MAC", "02:00:54:58:45:01").replace(":", ""))


def write_plist(path, obj, uid=0, gid=0, binary=False):
    d = os.path.dirname(path)
    if not os.path.isdir(d):
        os.makedirs(d)
        os.chown(d, uid, gid)
    with open(path, "wb") as f:
        plistlib.dump(obj, f, fmt=plistlib.FMT_BINARY if binary else plistlib.FMT_XML)
    os.chown(path, uid, gid)


def make_var(raw, var, work, args):
    with open(var, "wb") as f:
        f.truncate(VAR_SIZE)
    run("mkfs.hfsplus", "-s", "-J", "-v", "Data", var)          # case-sensitive, journaled (crashes leave it dirty)
    with Mount(raw, rw=False) as r, Mount(var) as v:
        run("cp", "-a", os.path.join(r, "private/var") + "/.", v)
        # files HFS-compressed on the rootfs come out empty: re-extract them decompressed
        for dp, dn, fn in os.walk(v):
            for f in fn:
                p = os.path.join(dp, f)
                if not os.path.islink(p) and os.path.getsize(p) == 0:
                    rel = "/private/var/" + os.path.relpath(p, v)
                    tmp = os.path.join(work, "x")
                    if subprocess.run([xpwn("hfsplus"), raw, "extract", rel, tmp], stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL).returncode == 0 and os.path.getsize(tmp):
                        st = os.stat(p)
                        os.remove(p); shutil.copy(tmp, p); os.chown(p, st.st_uid, st.st_gid); os.chmod(p, st.st_mode)
                    if os.path.exists(tmp):
                        os.remove(tmp)
        mob = os.path.join(v, "mobile/Library/Preferences")
        write_plist(os.path.join(v, "db/com.apple.xpc.launchd/disabled.plist"),
                    dict({k: True for k in DISABLED}, **{"com.apple.identityservicesd": False}))
        write_plist(os.path.join(mob, "com.apple.springboard.plist"),
                    {"SBAutoLockTime": -1, "SBAutoDimTime": -1, "SBDontDimOrLockOnAC": True, "SBDontLockAfterCrash": True,
                     "SBLastSystemVersion": "13G36", "SBShowBatteryPercentage": True}, 501, 501, True)
        write_plist(os.path.join(mob, ".GlobalPreferences.plist"),
                    {"AppleLanguages": ["en-US"], "AppleLanguagesDidMigrate": "9.3.5", "AppleLocale": "en_US",
                     "AddingEmojiKeybordHandled": True}, 501, 501, True)
        write_plist(os.path.join(mob, "com.apple.purplebuddy.plist"), {"PaymentMiniBuddy3Ran": True}, 501, 501, True)
        for base, uid in ((mob, 501), (os.path.join(v, "root/Library/Preferences"), 0)):
            write_plist(os.path.join(base, "com.apple.migration.plist"), MIGRATION, uid, uid)
            for u in ("00000000-0000-0000-0000-000000000000", "54425349-4F53-4558-5935-343230303031"):
                write_plist(os.path.join(base, "ByHost", f"com.apple.migration.{u}.plist"), MIGRATION, uid, uid)
        write_plist(os.path.join(v, "root/Library/Lockdown/data_ark.plist"),
                    {"-ActivationStateAcknowledged": True, "-BrickState": False, "-DeviceName": "iPad",
                     "-ProtocolVersion": "2", "-UseRaptorCerts": False, "com.apple.mobile.chaperone-migrated": True,
                     "com.apple.international-Language": "en-US", "com.apple.international-Locale": "en_US",
                     "com.apple.who-epoch_build": "13G36", "com.apple.who-uptodate": 2,
                     "com.apple.who-uptodate_build": "13G36"})
        # Wi-Fi: en0 as the built-in IEEE80211 interface (MAC = the tab's own, efs/wifi/.mac.info)
        write_plist(os.path.join(v, "preferences/SystemConfiguration/NetworkInterfaces.plist"),
                    {"Interfaces": [{"Active": True, "BSD Name": "en0", "IOBuiltin": True, "IOInterfaceNamePrefix": "en",
                                     "IOInterfaceType": 6, "IOInterfaceUnit": 0, "IOMACAddress": WIFI_MAC,
                                     "SCNetworkInterfaceType": "IEEE80211",
                                     "SCNetworkInterfaceInfo": {"UserDefinedName": "Wi-Fi"}}], "Model": "iPad2,2"})
        os.makedirs(os.path.join(v, "root/Library/Logs"), exist_ok=True)
        os.chmod(os.path.join(v, "root/Library/Logs"), 0o777)
        if args.jailbreak:
            run("tar", "xzpf", fetch_freeze(work), "--numeric-owner", "--skip-old-files", "--strip-components=3",
                "-C", v, "./private/var")
        run("df", "-h", v)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ipsw", required=True, help="iPad2,2_9.3.5_13G36_Restore.ipsw")
    ap.add_argument("--stock-system", help="stock Android system.img (sparse) of the tab: Wi-Fi firmware + NVRAM")
    ap.add_argument("--jailbreak", action="store_true", help="pre-install the Cydia bootstrap (root stays read-only)")
    ap.add_argument("--touch-daemon", action="store_true", help="experimental exytouchd instance in place of ptpd")
    args = ap.parse_args()
    if os.geteuid() != 0:
        sys.exit("run as root (loop mounts): sudo -E python3 scripts/mkrootfs.py ...")
    fw, cdh = os.path.join(BUILD, "fw"), os.path.join(BUILD, "cdhash")
    os.makedirs(cdh, exist_ok=True)
    work = tempfile.mkdtemp(prefix="5420xnu-")
    raw = extract_firmware(args.ipsw, fw)
    if args.stock_system:
        wifi_pack(args.stock_system, fw)
    apply_rootfs(raw, os.path.join(BUILD, "rootfs-exy.raw"), work, cdh, args)
    make_var(raw, os.path.join(BUILD, "var-exy.raw"), work, args)
    shutil.rmtree(work)
    uid, gid = int(os.environ.get("SUDO_UID", 0)), int(os.environ.get("SUDO_GID", 0))
    if uid:
        run("chown", "-R", f"{uid}:{gid}", BUILD)
    print("done: build/rootfs-exy.raw -> SYSTEM, build/var-exy.raw -> USERDATA, then scripts/build-image.sh")


if __name__ == "__main__":
    main()
