package org.yukinoxnu.capture;

import java.util.*;

/** Read-only, vendor-neutral collection policy; also exercised on the build host. */
final class CapturePlan {
    static final long MIB=1048576L, IMAGE_BUDGET=768*MIB, ASSET_BUDGET=128*MIB;
    static final String[] PARTITIONS={"boot","vendor_boot","init_boot","dtbo","dtb","vbmeta","vbmeta_system","vbmeta_vendor","recovery","lk","abl","xbl","gz","tee"};
    static final String[] ASSET_ROOTS={"/vendor/firmware","/vendor/etc/firmware","/vendor/firmware_mnt/image","/odm/firmware","/odm/etc/firmware","/system/etc/firmware","/firmware/image","/vendor/lib/modules","/vendor_dlkm/lib/modules","/odm/lib/modules","/odm_dlkm/lib/modules","/system_dlkm/lib/modules"};
    static String quote(String s) {return "'"+s.replace("'","'\\''")+"'";}
    static String partition(String name) {
        if(!name.matches("[a-z0-9_]+"))throw new IllegalArgumentException("Invalid partition name");
        StringBuilder c=new StringBuilder("p=''; for d in /dev/block/by-name /dev/block/bootdevice/by-name /dev/block/platform/*/by-name /dev/block/platform/*/*/by-name; do if test -b \"$d/");
        c.append(name).append("\"; then p=\"$d/").append(name).append("\"; break; fi; done; test -n \"$p\" || exit 2; ");return c.toString();
    }
    // null means unknown: never choose an inactive A/B partition to fill a gap.
    static String slot(String suffix,String value,String ab,boolean plain,boolean a,boolean b) {
        suffix=suffix.trim();value=value.trim();ab=ab.trim();
        if(suffix.equals("_a") || suffix.equals("_b")) {
            if(!value.isEmpty() && !value.equals(suffix.substring(1)))return null;
            return suffix;
        }
        if(!suffix.isEmpty())return null;
        if(value.equals("a") || value.equals("b"))return "_"+value;
        if(!value.isEmpty())return null;
        return plain && !a && !b && !ab.equals("true") ? "":null;
    }
    static boolean allowedAsset(String path) {
        if(!path.startsWith("/") || path.contains("/../") || path.contains("/./") || path.endsWith("/..") || path.endsWith("/."))return false;
        for(int i=0;i<path.length();i++)if(Character.isISOControl(path.charAt(i)))return false;
        for(String root:ASSET_ROOTS)if(path.startsWith(root+"/"))return true;
        return false;
    }
    static final class Assets {
        final List<String> selected=new ArrayList<>();
        final List<Map<String,Object>> omitted=new ArrayList<>();
        long bytes;
        void add(String path,long size) {
            String why=null;
            if(!allowedAsset(path) || size<0)why="unsafe path or size";
            else if(selected.contains(path))return;
            else if(size>32*MIB)why="individual file exceeds 32 MiB";
            else if(selected.size()>=256 || size>ASSET_BUDGET-bytes)why="archive budget reached";
            if(why==null) {selected.add(path);bytes+=size;}
            else {Map<String,Object> item=new LinkedHashMap<>();item.put("path",path);item.put("bytes",size);item.put("reason",why);omitted.add(item);}
        }
    }
    static String attrs(String directories,String names) {
        return "for d in "+directories+"; do test -e \"$d\" || continue; printf '\\nNODE=%s\\n' \"$d\"; for n in "+names+"; do f=\"$d/$n\"; if test -f \"$f\" && test -r \"$f\"; then printf '\\nPATH=%s\\n' \"$f\"; head -c 32768 \"$f\"; printf '\\n'; fi; done; done";
    }
    static Map<String,String> commands() {
        Map<String,String> c=new LinkedHashMap<>();
        c.put("hardware/cpu-topology.txt",attrs("/sys/devices/system/cpu /sys/devices/system/cpu/cpu[0-9]*","possible present online offline kernel_max cpu_capacity topology/core_id topology/physical_package_id topology/cluster_id topology/core_siblings_list topology/thread_siblings_list regs/identification/midr_el1 regs/identification/revidr_el1 cpufreq/scaling_driver cpufreq/cpuinfo_min_freq cpufreq/cpuinfo_max_freq cpufreq/scaling_available_frequencies"));
        c.put("hardware/page-size.txt","getconf PAGESIZE");
        c.put("hardware/buses.txt","for b in platform i2c spi pci sdio usb; do for d in /sys/bus/$b/devices/*; do test -d \"$d\" || continue; printf '\\nDEVICE=%s DRIVER=%s OF=%s\\n' \"$d\" \"$(readlink \"$d/driver\")\" \"$(readlink \"$d/of_node\")\"; for n in modalias name uevent resource vendor device class irq; do f=\"$d/$n\"; if test -f \"$f\" && test -r \"$f\"; then printf '\\nPATH=%s\\n' \"$f\"; head -c 16384 \"$f\"; printf '\\n'; fi; done; done; done");
        c.put("hardware/input-capabilities.txt","getevent -lp");
        c.put("hardware/input-sysfs.txt",attrs("/sys/class/input/input*","name phys properties capabilities/ev capabilities/key capabilities/abs device/modalias"));
        c.put("hardware/gpu.txt",attrs("/sys/class/kgsl/kgsl-3d0 /sys/class/misc/mali0/device /sys/class/devfreq/*gpu* /sys/class/drm/card*/device","gpu_model gpu_available_frequencies available_frequencies modalias uevent"));
        c.put("hardware/power-supply.txt",attrs("/sys/class/power_supply/*","type present online status capacity voltage_now current_now temp charge_full charge_full_design charge_counter energy_full energy_now manufacturer model_name technology usb_type voltage_max current_max input_current_limit constant_charge_current_max"));
        c.put("hardware/thermal.txt",attrs("/sys/class/thermal/thermal_zone* /sys/class/thermal/cooling_device*","type temp policy max_state cur_state"));
        c.put("hardware/debug-resources.txt","for f in /sys/kernel/debug/gpio /sys/kernel/debug/clk/clk_summary /sys/kernel/debug/regulator/regulator_summary; do test -r \"$f\" || continue; printf '\\nPATH=%s\\n' \"$f\"; head -c 1048576 \"$f\"; done");
        c.put("storage/layout.txt","for d in /dev/block/by-name /dev/block/bootdevice/by-name /dev/block/platform/*/by-name /dev/block/platform/*/*/by-name /dev/block/mapper; do test -d \"$d\" || continue; printf '\\nDIRECTORY=%s\\n' \"$d\"; ls -l \"$d\"; done; for d in /sys/class/block/*; do test -d \"$d\" || continue; printf '\\nBLOCK=%s\\n' \"$d\"; for n in dev size start partition uevent queue/logical_block_size queue/physical_block_size; do test -r \"$d/$n\" || continue; printf '%s=' \"$n\"; head -c 8192 \"$d/$n\"; done; done");
        c.put("storage/fstab.txt","for f in /fstab.* /vendor/etc/fstab* /odm/etc/fstab* /system/etc/fstab*; do test -f \"$f\" || continue; printf '\\nPATH=%s\\n' \"$f\"; head -c 131072 \"$f\"; done");
        c.put("firmware/loader-config.txt","for f in /ueventd.rc /vendor/ueventd.rc /odm/ueventd.rc /system/etc/ueventd.rc /vendor/etc/ueventd.rc /odm/etc/ueventd.rc; do test -f \"$f\" || continue; printf '\\nPATH=%s\\n' \"$f\"; head -c 262144 \"$f\"; done");
        c.put("firmware/vintf.txt","for f in /vendor/manifest.xml /vendor/etc/vintf/manifest.xml /vendor/etc/vintf/manifest/*.xml /odm/etc/vintf/manifest.xml /odm/etc/vintf/manifest/*.xml; do test -f \"$f\" || continue; printf '\\nPATH=%s\\n' \"$f\"; head -c 131072 \"$f\"; done");
        c.put("hardware/wifi-phy.txt","iw phy");
        c.put("hardware/wifi-device.txt",attrs("/sys/class/net/wlan* /sys/class/net/wifi*","address type device/modalias device/uevent"));
        return c;
    }
    static String assetInventory() {
        StringBuilder s=new StringBuilder("for d in");for(String p:ASSET_ROOTS)s.append(' ').append(quote(p));
        // Do not follow symlinks into user data or read arbitrary runtime sysfs attributes.
        return s.append("; do test -d \"$d\" || continue; find \"$d\" -type f -exec stat -c '%s\t%n' {} \\;; done").toString();
    }
}
