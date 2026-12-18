package org.yukinoxnu.capture;

import java.nio.charset.StandardCharsets;
import java.util.*;

public final class AndroidCapturePlanTest {
    static void check(boolean value) {if(!value)throw new AssertionError();}
    public static void main(String[] args) throws Exception {
        check("_b".equals(CapturePlan.slot("_b\n","b\n","true",false,true,true)));
        check("_a".equals(CapturePlan.slot("","a","true",false,true,true)));
        check(CapturePlan.slot("_a","b","true",false,true,true)==null);
        check(CapturePlan.slot("","","true",true,true,true)==null);
        check(CapturePlan.slot("","","",true,true,false)==null);
        check("".equals(CapturePlan.slot("","","false",true,false,false)));
        check(CapturePlan.slot("_c","","false",true,false,false)==null);
        check(CapturePlan.slot("","","false",false,false,false)==null);
        try {CapturePlan.partition("boot_b; reboot");throw new AssertionError();}catch(IllegalArgumentException expected){}
        check(CapturePlan.allowedAsset("/vendor/firmware/foo bar's.bin"));
        for(String bad:new String[]{"/data/vendor/wifi/passwords","/vendor/firmware/../secret","/vendor/firmware/./x","/vendor/firmware/..","/vendor/firmware2/a","/vendor/firmware/x\ny"})check(!CapturePlan.allowedAsset(bad));
        CapturePlan.Assets files=new CapturePlan.Assets();
        for(int i=0;i<4;i++)files.add("/vendor/firmware/part"+i,32*CapturePlan.MIB);
        files.add("/vendor/firmware/part0",32*CapturePlan.MIB);
        files.add("/vendor/firmware/overflow",1);
        files.add("/vendor/firmware/huge",33*CapturePlan.MIB);
        files.add("/data/secret",10);
        check(files.selected.size()==4 && files.bytes==CapturePlan.ASSET_BUDGET && files.omitted.size()==3);
        String unusual="/vendor/firmware/a ' ; $(echo unsafe) `echo unsafe` file.bin";
        Process quoted=new ProcessBuilder("/bin/sh","-c","printf '%s' "+CapturePlan.quote(unusual)).start();
        byte[] actual=quoted.getInputStream().readAllBytes();check(quoted.waitFor()==0);
        check(unusual.equals(new String(actual,StandardCharsets.UTF_8)));
        List<String> commands=new ArrayList<>(CapturePlan.commands().values());
        commands.add(CapturePlan.assetInventory());commands.add(CapturePlan.partition("boot_b")+"cat \"$p\"");
        for(String command:commands) {
            Process shell=new ProcessBuilder("/bin/sh","-n","-c",command).inheritIO().start();
            check(shell.waitFor()==0);
        }
        System.out.println("Android capture plan: active/inactive/unknown/slotless safety, path traversal, duplicate and archive budgets PASS");
        System.out.println("Android capture shell: all command syntax and literal hostile firmware path quoting PASS");
    }
}
