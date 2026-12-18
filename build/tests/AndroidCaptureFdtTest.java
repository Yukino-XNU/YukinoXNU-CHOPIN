package org.yukinoxnu.capture;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public final class AndroidCaptureFdtTest {
    private static void put(byte[] p,int at,int n) {p[at]=(byte)(n>>>24);p[at+1]=(byte)(n>>>16);p[at+2]=(byte)(n>>>8);p[at+3]=(byte)n;}
    private static void little(byte[] p,int at,int n) {p[at]=(byte)n;p[at+1]=(byte)(n>>>8);p[at+2]=(byte)(n>>>16);p[at+3]=(byte)(n>>>24);}
    private static void check(boolean good) {if(!good)throw new AssertionError();}
    private static void reject(byte[] b) throws Exception {try{Fdt.inspect(b);throw new AssertionError("bad FDT accepted");}catch(IOException expected){}}
    private static byte[] tag() {
        byte[] p=new byte[64];little(p,0,0xfe612000);little(p,8,0x10001);little(p,12,12000);little(p,16,32*1048576);
        byte[] name="alternate_panel_dsc_cmd".getBytes(StandardCharsets.US_ASCII);System.arraycopy(name,0,p,20,name.length);return p;
    }
    private static byte[] tree() throws Exception {
        ByteArrayOutputStream b=new ByteArrayOutputStream();DataOutputStream d=new DataOutputStream(b);
        d.writeInt(1);d.writeInt(0); // root and aligned empty string
        d.writeInt(1);d.write(new byte[]{'c','h','o','s','e','n',0,0});
        d.writeInt(3);d.writeInt(64);d.writeInt(0);d.write(tag());
        d.writeInt(2);d.writeInt(2);d.writeInt(9);
        byte[] structure=b.toByteArray(),strings="atag,videolfb\0".getBytes(StandardCharsets.US_ASCII);
        byte[] out=new byte[56+structure.length+strings.length];put(out,0,0xd00dfeed);put(out,4,out.length);
        put(out,8,56);put(out,12,56+structure.length);put(out,16,40);put(out,20,17);put(out,24,16);put(out,32,strings.length);put(out,36,structure.length);
        System.arraycopy(structure,0,out,56,structure.length);System.arraycopy(strings,0,out,56+structure.length,strings.length);return out;
    }
    public static void main(String[] args) throws Exception {
        byte[] valid=tree();Map<String,Object> result=Fdt.inspect(valid);
        Map<?,?> video=(Map<?,?>)result.get("bootloader_video");
        check(video.get("panel_driver").equals("alternate_panel_dsc_cmd"));check(video.get("framebuffer_base").equals("0xfe612000"));
        check(video.get("fps_x100").equals(12000L));check(result.get("node_count").equals(2));
        for(int n=0;n<valid.length;++n)reject(Arrays.copyOf(valid,n));
        for(int offset:new int[]{4,8,12,32,36}){byte[] bad=valid.clone();put(bad,offset,0x7fffffff);reject(bad);}
        byte[] bad=valid.clone();put(bad,12,56);reject(bad);
        bad=valid.clone();put(bad,56,99);reject(bad);
        byte[] videoBad=tag();Arrays.fill(videoBad,20,videoBad.length,(byte)'x');
        try{Fdt.videoTag(videoBad);throw new AssertionError();}catch(IOException expected){}
        System.out.println("Android capture FDT: alternate panel, little-endian handoff, every truncation, offset/size overflow and malformed tokens PASS");
    }
}
