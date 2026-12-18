package org.yukinoxnu.capture;

import android.content.Context;
import android.os.Build;
import org.json.JSONObject;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.text.SimpleDateFormat;
import java.util.*;
import java.util.concurrent.*;
import java.util.zip.*;

/** Explicit read-only root commands. Outputs always belong to the app UID. */
public final class Collector {
    public interface Progress { void update(String message); }
    private final File dir;
    private final Progress progress;
    private final List<Map<String,Object>> records=new ArrayList<>();
    private final ExecutorService readers=Executors.newFixedThreadPool(2);
    private final Map<String,Object> report=new LinkedHashMap<>();
    private boolean rooted=true;
    private long imageBytes;
    private final List<Map<String,Object>> imagesReport=new ArrayList<>();
    private static final class Result {
        int exit; boolean timeout,truncated; File file;
        Map<String,Object> metadata;
        boolean ok() { return exit==0 && !timeout && !truncated; }
    }
    private Collector(Context context,Progress p) throws IOException {
        progress=p;
        File base=new File(context.getFilesDir(),"captures");
        dir=new File(base,new SimpleDateFormat("yyyyMMdd-HHmmss",Locale.ROOT).format(new Date())+"-"+UUID.randomUUID().toString().substring(0,8));
        if (!dir.mkdirs()) throw new IOException("无法创建采集目录");
    }
    private static String quote(String s) { return CapturePlan.quote(s); }
    private static void drain(InputStream in,OutputStream out,long limit,boolean[] cut) throws IOException {
        byte[] b=new byte[16384];long used=0;
        try (InputStream source=in;OutputStream target=out) {
            int n;
            while ((n=source.read(b))!=-1) {
                int keep=(int)Math.min(n,Math.max(0,limit-used));
                if (keep>0) target.write(b,0,keep);
                used+=n;if (used>limit) cut[0]=true;
            }
        }
    }
    private Result run(String name,String command,long cap,int seconds,boolean first) throws Exception {
        progress.update("正在读取："+name);
        File output=new File(dir,name);File parent=output.getParentFile();
        if (!parent.exists() && !parent.mkdirs()) throw new IOException("创建输出目录失败");
        String shell=first ? command:"/system/bin/toybox timeout -s KILL "+seconds+" /system/bin/sh -c "+quote(command);
        Result r=new Result();r.file=output;r.exit=-1;
        // Missing su is a recorded capability gap, not a reason to discard public evidence.
        Process process;
        try {process=(rooted ? new ProcessBuilder("su","-c",shell):new ProcessBuilder("/system/bin/sh","-c",shell)).start();}
        catch(IOException e) {
            try(OutputStream empty=new FileOutputStream(output)) {}
            record(r,name,e.toString());return r;
        }
        process.getOutputStream().close();
        boolean[] cut={false},errCut={false};ByteArrayOutputStream errors=new ByteArrayOutputStream();
        Future<?> stdout=readers.submit(()->{try { drain(process.getInputStream(),new FileOutputStream(output),cap,cut); } catch(IOException e) { throw new UncheckedIOException(e); }});
        Future<?> stderr=readers.submit(()->{try { drain(process.getErrorStream(),errors,16384,errCut); } catch(IOException e) { throw new UncheckedIOException(e); }});
        try {
            r.timeout=!process.waitFor(first ? 90:seconds+4,TimeUnit.SECONDS);
            if (r.timeout) process.destroyForcibly();
            try { stdout.get(3,TimeUnit.SECONDS);stderr.get(3,TimeUnit.SECONDS); }
            catch (TimeoutException e) {process.getInputStream().close();process.getErrorStream().close();throw new IOException("采集输出未结束："+name);}
            r.exit=process.isAlive() ? -1:process.exitValue();r.truncated=cut[0];
        } finally { if (process.isAlive()) process.destroyForcibly(); }
        record(r,name,errors.toString("UTF-8"));return r;
    }
    private void record(Result r,String name,String errors) throws Exception {
        Map<String,Object> item=new LinkedHashMap<>();item.put("file",name);item.put("exit",r.exit);
        item.put("timeout",r.timeout);item.put("truncated",r.truncated);item.put("bytes",r.file.length());
        item.put("sha256",hash(r.file));item.put("stderr",errors);records.add(item);r.metadata=item;
    }
    private Result read(String name,String path,long cap) throws Exception {
        return run(name,"test -r "+quote(path)+" && cat "+quote(path),cap,12,false);
    }
    private static String text(File f) throws IOException { return new String(Files.readAllBytes(f.toPath()),StandardCharsets.UTF_8); }
    private static String hash(File f) throws Exception {
        MessageDigest md=MessageDigest.getInstance("SHA-256");byte[] b=new byte[65536];
        try (InputStream in=new FileInputStream(f)) { int n;while((n=in.read(b))!=-1)md.update(b,0,n); }
        StringBuilder s=new StringBuilder();for(byte v:md.digest())s.append(String.format("%02x",v&255));return s.toString();
    }
    private void header(String part,String slot,boolean images) throws Exception {
        String name=part+slot,locate=CapturePlan.partition(name);
        Result info=run("boot/"+name+".info",locate+"printf '%s\\n' \"$(readlink -f \"$p\")\"; blockdev --getsize64 \"$p\"",16384,12,false);
        if(!info.ok())return;
        String[] lines=text(info.file).trim().split("\\n");long size;
        try {size=Long.parseLong(lines[lines.length-1].trim());}catch(NumberFormatException e){return;}
        if(size<=0)return;
        run("boot/"+name+".header",locate+"dd if=\"$p\" bs=4096 count=1",4096,12,false);
        if (!images) return;
        Map<String,Object> entry=new LinkedHashMap<>();entry.put("partition",name);entry.put("source",lines[0]);entry.put("source_bytes",size);imagesReport.add(entry);
        if(size>256*CapturePlan.MIB || size>CapturePlan.IMAGE_BUDGET-imageBytes || dir.getUsableSpace()<size*2+128*CapturePlan.MIB) {
            entry.put("status","skipped: size budget or free storage");return;
        }
        String c=locate+"n=$(blockdev --getsize64 \"$p\") || exit 3; test \"$n\" = "+size+" || exit 4; cat \"$p\"";
        Result image=run("boot/"+name+".img",c,size,60,false);imageBytes+=image.file.length();
        Result sourceHash=run("boot/"+name+".sha256",locate+"sha256sum \"$p\"",16384,60,false);
        String source=text(sourceHash.file).trim().split("\\s+")[0];
        boolean verified=image.ok() && image.file.length()==size && sourceHash.ok() && source.matches("[a-fA-F0-9]{64}") && source.equalsIgnoreCase(hash(image.file));
        entry.put("verified",verified);entry.put("status",verified ? "complete: length and source SHA-256 matched":"incomplete or source checksum unavailable; do not flash");
        if(!verified) {
            File bad=new File(image.file.getPath()+".unverified");if(!image.file.renameTo(bad))throw new IOException("无法标记不完整镜像");
            image.metadata.put("file","boot/"+bad.getName());image.metadata.put("validation_failed",true);
        }
    }
    public static File collect(Context context,boolean images,boolean assets,Progress p) throws Exception {
        Collector c=new Collector(context,p);
        try { return c.capture(images,assets); } finally { c.readers.shutdownNow(); }
    }
    private File capture(boolean images,boolean assets) throws Exception {
        long started=System.nanoTime();
        report.put("schema","org.yukinoxnu.capture/2");report.put("captured_at_utc",new SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'",Locale.ROOT) {{ setTimeZone(TimeZone.getTimeZone("UTC")); }}.format(new Date()));
        report.put("capture_stage","android-running; runtime display state is not bootloader register state");
        report.put("model",Build.MODEL);report.put("manufacturer",Build.MANUFACTURER);report.put("device",Build.DEVICE);report.put("hardware",Build.HARDWARE);
        report.put("sdk",Build.VERSION.SDK_INT);report.put("automatic_application",false);
        Result root=run("root.txt","/system/bin/id -u",4096,90,true);
        rooted=root.ok() && text(root.file).trim().equals("0");report.put("root_granted",rooted);
        if(!rooted)progress.update("未获得 root，继续导出公开资料；受限项目会记录为缺失。");
        String props="ro.product.device ro.product.model ro.product.board ro.product.manufacturer ro.product.cpu.abilist ro.board.platform ro.hardware ro.soc.model ro.soc.manufacturer ro.boot.slot_suffix ro.boot.slot ro.boot.hardware.sku ro.boot.hwversion ro.boot.product.hardware.sku ro.boot.lcm ro.boot.panel ro.boot.panel_name ro.build.fingerprint ro.vendor.build.fingerprint ro.build.version.release ro.build.version.sdk ro.product.first_api_level ro.build.ab_update ro.virtual_ab.enabled ro.virtual_ab.compression.enabled ro.boot.dynamic_partitions ro.boot.boot_devices ro.boot.bootdevice ro.boot.bootloader ro.boot.verifiedbootstate ro.boot.vbmeta.device_state ro.boot.flash.locked ro.boot.hypervisor.version";
        run("properties.txt","for p in "+props+"; do printf '%s=' \"$p\"; getprop \"$p\"; done",65536,12,false);
        Result slotResult=run("slot.txt","getprop ro.boot.slot_suffix",4096,12,false);
        Result fallback=run("slot-fallback.txt","getprop ro.boot.slot",4096,12,false);
        Result ab=run("ab.txt","getprop ro.build.ab_update",4096,12,false);
        boolean[] bootNames=new boolean[3];int bi=0;
        for(String name:new String[]{"boot","boot_a","boot_b"})bootNames[bi++]=run("boot/"+name+".exists",CapturePlan.partition(name)+"printf 'present\\n'",4096,12,false).ok();
        String slot=CapturePlan.slot(text(slotResult.file),text(fallback.file),text(ab.file),bootNames[0],bootNames[1],bootNames[2]);
        report.put("active_slot",slot==null ? "unknown: raw boot images skipped":slot.isEmpty() ? "non-A/B":slot);
        Result fdt=read("live.dtb","/sys/firmware/fdt",8*1048576L);
        boolean parsed=false;
        if (fdt.ok() && fdt.file.length()>0) {
            try { report.put("fdt",Fdt.inspect(Files.readAllBytes(fdt.file.toPath())));parsed=true; }
            catch (IOException e) {report.put("fdt_error",e.getMessage());}
        }
        Result tag=read("chosen/atag,videolfb.bin","/sys/firmware/devicetree/base/chosen/atag,videolfb",4096);
        if (!tag.ok() || tag.file.length()==0) tag=read("chosen/atag,videolfb-proc.bin","/proc/device-tree/chosen/atag,videolfb",4096);
        if (tag.ok() && tag.file.length()>0) {
            try {report.put("bootloader_video",Fdt.videoTag(Files.readAllBytes(tag.file.toPath())));} catch(IOException e) {report.put("video_tag_error",e.getMessage());}
        }
        for (String key:new String[]{"atag,videolfb-fb_base_l","atag,videolfb-fb_base_h","atag,videolfb-vramSize"})
            read("chosen/"+key+".bin","/sys/firmware/devicetree/base/chosen/"+key,4096);
        run("device-tree.tar","if test -d /sys/firmware/devicetree/base; then tar -C /sys/firmware/devicetree/base -cf - .; elif test -d /proc/device-tree; then tar -C /proc/device-tree -cf - .; else exit 2; fi",16*1048576L,20,false);
        read("proc/cmdline.txt","/proc/cmdline",65536);read("proc/bootconfig.txt","/proc/bootconfig",262144);
        read("proc/iomem.txt","/proc/iomem",1048576);read("proc/meminfo.txt","/proc/meminfo",65536);
        for(String name:new String[]{"cpuinfo","interrupts","partitions","modules","version"})read("proc/"+name+".txt","/proc/"+name,2*1048576L);
        read("kernel/config.gz","/proc/config.gz",4*1048576L);
        for(Map.Entry<String,String> command:CapturePlan.commands().entrySet())run(command.getKey(),command.getValue(),4*1048576L,15,false);
        run("kernel.txt","uname -a",65536,12,false);
        run("dmesg.txt","dmesg",8*1048576L,15,false);
        run("display-service.txt","dumpsys display",4*1048576L,15,false);
        run("surfaceflinger.txt","dumpsys SurfaceFlinger",4*1048576L,15,false);
        run("display-size.txt","wm size; wm density",65536,12,false);
        for(String service:new String[]{"sensorservice","battery","thermalservice","media.audio_flinger"})run("services/"+service+".txt","dumpsys "+service,2*1048576L,15,false);
        String sys="for d in /sys/class/graphics/fb* /sys/class/drm/card*-DSI-* /sys/class/mi_display/disp-DSI-*; do test -d \"$d\" || continue; for n in name virtual_size bits_per_pixel stride modes mode status enabled dpms panel_info panel_name panel_vendor; do f=\"$d/$n\"; if test -r \"$f\"; then printf '\\nPATH=%s\\n' \"$f\"; cat \"$f\"; fi; done; done";
        run("display-sysfs.txt",sys,1048576,15,false);
        run("drm-state.txt","for f in /sys/kernel/debug/dri/*/state; do test -r \"$f\" || continue; printf '\\nPATH=%s\\n' \"$f\"; cat \"$f\"; done",2*1048576L,15,false);
        run("pstore.tar","test -d /sys/fs/pstore && tar -C /sys/fs/pstore -cf - .",8*1048576L,15,false);
        if(rooted && slot!=null)for(String part:CapturePlan.PARTITIONS)header(part,slot,images);
        collectAssets(assets && rooted);
        report.put("boot_images",imagesReport);report.put("firmware_modules_requested",assets);
        report.put("fdt_parsed",parsed);report.put("full_boot_images_requested",images);
        report.put("artifacts",records);int failures=0;for(Map<String,Object> r:records)
            if (!r.get("exit").equals(0) || r.get("timeout").equals(true) || r.get("truncated").equals(true) || Boolean.TRUE.equals(r.get("validation_failed"))) ++failures;
        report.put("unavailable_or_incomplete_artifacts",failures);
        report.put("use","Offline porting evidence for devices/, platform/ and common code; review before generating patches. Not a flashable adaptation or proof of hardware support.");
        report.put("limits",Arrays.asList("Android runtime resources are not bootloader handoff register state.","Runtime page size does not establish all hardware-supported translation granules.","Firmware and modules are binaries, not kernel driver source.","Factory calibration partitions, userdata, accounts and saved Wi-Fi credentials are not collected.","Missing, truncated, skipped or unverified data is not a complete backup.","Bring-up, power sequencing, secure firmware calls, DMA and interrupts still require owner-operated hardware tests."));
        report.put("privacy","Device trees, kernel logs, firmware and boot images can contain device identifiers; review before publishing. No network upload is performed.");
        report.put("elapsed_seconds",(System.nanoTime()-started)/1000000000L);
        File manifest=new File(dir,"adaptation.json");
        try (Writer out=new OutputStreamWriter(new FileOutputStream(manifest),StandardCharsets.UTF_8)) {out.write(new JSONObject(report).toString(2));}
        progress.update("正在生成适配包…");
        File zip=new File(dir.getParentFile(),"YukinoXNU-"+safe(Build.DEVICE)+"-"+dir.getName()+".zip");
        File partial=new File(zip.getPath()+".partial");
        try (ZipOutputStream out=new ZipOutputStream(new BufferedOutputStream(new FileOutputStream(partial)))) { zip(dir,dir,out); }
        if (!partial.renameTo(zip)) throw new IOException("发布采集包失败");
        progress.update("采集完成（"+(rooted ? "root":"无 root，资料受限")+"）。缺失或受限项目："+failures+"；请查看 adaptation.json，不能视为完整备份。\n"+zip.getName());return zip;
    }
    private void collectAssets(boolean include) throws Exception {
        Result inventory=run("firmware/inventory.tsv",CapturePlan.assetInventory(),4*1048576L,25,false);
        CapturePlan.Assets plan=new CapturePlan.Assets();
        for(String line:text(inventory.file).split("\\n")) {
            int tab=line.indexOf('\t');if(tab<1)continue;
            try {plan.add(line.substring(tab+1),Long.parseLong(line.substring(0,tab)));}catch(NumberFormatException ignored){}
        }
        report.put("asset_inventory_complete",inventory.ok());report.put("asset_omissions",plan.omitted);
        report.put("asset_selected_paths",plan.selected);report.put("asset_selected_bytes",plan.bytes);
        report.put("asset_payload_included",include && !plan.selected.isEmpty() && dir.getUsableSpace()>plan.bytes*2+128*CapturePlan.MIB);
        if(!Boolean.TRUE.equals(report.get("asset_payload_included")))return;
        StringBuilder command=new StringBuilder("tar -C / -cf -");for(String path:plan.selected)command.append(' ').append(quote(path.substring(1)));
        Result archive=run("firmware/firmware-modules.tar",command.toString(),CapturePlan.ASSET_BUDGET+4*CapturePlan.MIB,60,false);
        report.put("asset_archive_complete",archive.ok());
    }
    private static String safe(String s) {return s.replaceAll("[^A-Za-z0-9_.-]","_");}
    private static void zip(File root,File current,ZipOutputStream out) throws IOException {
        File[] files=current.listFiles();if(files==null)throw new IOException("读取采集目录失败");Arrays.sort(files);
        byte[] b=new byte[65536];
        for(File f:files) {
            if(f.isDirectory()) {zip(root,f,out);continue;}
            String name=root.toPath().relativize(f.toPath()).toString();out.putNextEntry(new ZipEntry(name));
            try(InputStream in=new FileInputStream(f)) {int n;while((n=in.read(b))!=-1)out.write(b,0,n);}out.closeEntry();
        }
    }
}
