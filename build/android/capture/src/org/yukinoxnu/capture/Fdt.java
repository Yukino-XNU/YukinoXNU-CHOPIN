package org.yukinoxnu.capture;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Bounded parser for exported FDT data, never a source of writable MMIO. */
public final class Fdt {
    private Fdt() {}
    private static int word(byte[] b, int p) throws IOException {
        if (p < 0 || p > b.length - 4) throw new IOException("FDT word outside input");
        return (b[p]&255)<<24 | (b[p+1]&255)<<16 | (b[p+2]&255)<<8 | b[p+3]&255;
    }
    private static int range(int start, int n, int end) throws IOException {
        if (start < 0 || n < 0 || start > end || n > end-start) throw new IOException("FDT range outside input");
        return start+n;
    }
    private static String string(byte[] b, int start, int end) throws IOException {
        int p=start;
        while (p<end && b[p]!=0) ++p;
        if (p==end) throw new IOException("Unterminated FDT string");
        return new String(b,start,p-start,StandardCharsets.UTF_8);
    }
    private static String hex(byte[] b, int max) {
        StringBuilder s=new StringBuilder();
        for (int i=0;i<Math.min(b.length,max);++i) s.append(String.format("%02x",b[i]&255));
        return s.toString();
    }
    private static long le(byte[] b,int p) {
        return (long)(b[p]&255) | (long)(b[p+1]&255)<<8 | (long)(b[p+2]&255)<<16 | (long)(b[p+3]&255)<<24;
    }
    public static Map<String,Object> videoTag(byte[] b) throws IOException {
        if (b.length<22 || b.length>4096) throw new IOException("Invalid tag_videolfb length");
        int end=20;
        while (end<b.length && b[end]!=0) {
            if (end>=148 || b[end]<32 || (b[end]&255)>126) throw new IOException("Invalid panel driver name");
            ++end;
        }
        if (end==20 || end==b.length) throw new IOException("Missing panel driver terminator");
        long base=le(b,0) | le(b,4)<<32, size=le(b,16);
        if (base<=0 || size==0 || base>Long.MAX_VALUE-size) throw new IOException("Invalid framebuffer reservation");
        Map<String,Object> r=new LinkedHashMap<>();
        r.put("format","mediatek-tag_videolfb-le");
        r.put("panel_driver",new String(b,20,end-20,StandardCharsets.US_ASCII));
        r.put("framebuffer_base",String.format("0x%x",base));r.put("reserved_bytes",size);
        r.put("panel_flags",String.format("0x%x",le(b,8)));r.put("fps_x100",le(b,12));
        r.put("geometry_source","Inspect raw DRM/fb sysfs and display service reports; reservation is not a mode");
        return r;
    }
    private static boolean display(String s) {
        s=s.toLowerCase(java.util.Locale.ROOT);
        return s.contains("panel") || s.contains("lcm") || s.contains("dsi") || s.contains("display") || s.contains("ovl") || s.contains("mutex");
    }
    private static final class Node {
        final String path; final Map<String,byte[]> props=new LinkedHashMap<>();
        Node(String p) { path=p; }
    }
    public static Map<String,Object> inspect(byte[] b) throws IOException {
        if (b.length<40 || b.length>16*1024*1024 || word(b,0)!=0xd00dfeed) throw new IOException("Invalid FDT header");
        int total=word(b,4), structure=word(b,8), strings=word(b,12), version=word(b,20);
        if (total<40 || total>b.length || version<17) throw new IOException("Invalid FDT size/version");
        int structEnd=range(structure,word(b,36),total), stringEnd=range(strings,word(b,32),total);
        if (structure<40 || strings<40 || (structure<stringEnd && strings<structEnd)) throw new IOException("Overlapping FDT blocks");
        int at=structure, count=0, properties=0; boolean finished=false, rootSeen=false;
        List<Node> stack=new ArrayList<>(), nodes=new ArrayList<>();
        Map<String,Object> out=new LinkedHashMap<>();out.put("total_bytes",total);
        while (at<structEnd) {
            int token=word(b,at);at+=4;
            if (token==1) {
                String name=string(b,at,Math.min(structEnd,at+257));
                if (name.contains("/") || (!rootSeen && !name.isEmpty()) || (rootSeen && stack.isEmpty())) throw new IOException("Invalid FDT node path");
                at=range(at,name.getBytes(StandardCharsets.UTF_8).length+1,structEnd);at=(at+3)&~3;
                if (++count>8192 || stack.size()>=64) throw new IOException("FDT node limit");
                String path=stack.isEmpty() ? "":stack.get(stack.size()-1).path+"/"+name;
                Node n=new Node(path);stack.add(n);nodes.add(n);rootSeen=true;
            } else if (token==2) {
                if (stack.isEmpty()) throw new IOException("Unbalanced FDT node");stack.remove(stack.size()-1);
            } else if (token==3) {
                if (stack.isEmpty() || at>structEnd-8 || ++properties>32768) throw new IOException("Invalid FDT property");
                int length=word(b,at), offset=word(b,at+4);at+=8;
                if (offset<0 || offset>=stringEnd-strings || length>2*1024*1024) throw new IOException("Invalid FDT property bounds");
                String name=string(b,strings+offset,stringEnd);int end=range(at,length,structEnd);
                if (stack.get(stack.size()-1).props.put(name,Arrays.copyOfRange(b,at,end))!=null) throw new IOException("Duplicate FDT property");
                at=(end+3)&~3;
            } else if (token==4) {
                // NOP
            } else if (token==9) {
                if (!rootSeen || !stack.isEmpty()) throw new IOException("Unbalanced FDT end");finished=true;break;
            } else throw new IOException("Unknown FDT token");
        }
        if (!finished) throw new IOException("Missing FDT end");
        List<Object> found=new ArrayList<>();
        for (Node n:nodes) {
            byte[] compatible=n.props.get("compatible");
            String c=compatible==null ? "":new String(compatible,StandardCharsets.UTF_8).replace('\0',' ');
            if (n.path.isEmpty()) {
                byte[] model=n.props.get("model");if (model!=null) out.put("model",new String(model,StandardCharsets.UTF_8).replace("\0",""));
                out.put("compatible",c.trim());
            }
            if (n.path.equals("/chosen") || n.path.equals("/chosen@0")) {
                byte[] tag=n.props.get("atag,videolfb");
                if (tag!=null) {
                    try { out.put("bootloader_video",videoTag(tag)); }
                    catch (IOException e) { out.put("bootloader_video_error",e.getMessage()); }
                }
            }
            if (display(n.path) || display(c)) {
                Map<String,Object> item=new LinkedHashMap<>();item.put("path",n.path);item.put("compatible",c.trim());
                for (String key:new String[]{"status","reg","#address-cells","#size-cells","width","height","stride","format","native-mode"}) {
                    byte[] v=n.props.get(key);if (v!=null) item.put(key+"_hex",hex(v,512));
                }
                found.add(item);
            }
        }
        out.put("display_nodes",found);out.put("node_count",count);return out;
    }
}
