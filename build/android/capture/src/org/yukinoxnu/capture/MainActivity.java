package org.yukinoxnu.capture;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowManager;
import android.widget.*;
import java.io.*;
import java.lang.ref.WeakReference;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;

public final class MainActivity extends Activity {
    private static final Handler MAIN=new Handler(Looper.getMainLooper());
    private static final ExecutorService WORK=Executors.newSingleThreadExecutor();
    private static volatile boolean busy;
    private static volatile File archive;
    private static volatile String message="在需要适配的手机上运行，并授予 root。";
    private static WeakReference<MainActivity> visible=new WeakReference<>(null);
    private TextView status;private Button start,save;private CheckBox images,assets;
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (archive==null) {
            String path=getSharedPreferences("capture",MODE_PRIVATE).getString("archive",null);
            if(path!=null) { File f=new File(path);try {if(f.isFile() && f.getCanonicalPath().startsWith(getFilesDir().getCanonicalPath()+File.separator))archive=f;}catch(IOException ignored){} }
        }
        int pad=(int)(20*getResources().getDisplayMetrics().density);
        LinearLayout body=new LinearLayout(this);body.setOrientation(LinearLayout.VERTICAL);body.setPadding(pad,pad,pad,pad);body.setFitsSystemWindows(true);
        ScrollView scroll=new ScrollView(this);scroll.setFillViewport(true);scroll.addView(body);setContentView(scroll);
        TextView title=new TextView(this);title.setText("YukinoXNU\n适配信息采集");title.setTextSize(27);body.addView(title);
        TextView intro=new TextView(this);intro.setText("让机主在目标手机上运行，导出供适配人员分析的资料。支持 Android 8.0 及以上；建议先在 Magisk / KernelSU / APatch 授权 root。未授权也可导出公开信息。\n\n采集设备树、分区布局、CPU / 内存、屏幕 / 触摸、总线、充电、内核配置与日志、驱动和固件清单。\n\n只读采集，不刷分区、不切换槽位、不重启、不自动上传。ZIP 可能含设备标识，请私下交给适配人员。不会读取账户、保存的 Wi-Fi 密码或用户应用数据。\n\n运行态资料无法替代启动时序和真机测试；缺项会记录在 adaptation.json。请保持程序在前台，建议留出 2 GB 空间。\n");intro.setTextSize(16);body.addView(intro);
        images=new CheckBox(this);images.setText("附带当前槽引导镜像（推荐；总计最多 768 MiB，校验长度与 SHA-256）");images.setChecked(true);body.addView(images);
        assets=new CheckBox(this);assets.setText("附带固件和内核模块（推荐；总计最多 128 MiB，超限项目列出）");assets.setChecked(true);body.addView(assets);
        start=new Button(this);start.setText("授权 root 并开始采集");body.addView(start);
        save=new Button(this);save.setText("保存适配包 ZIP");body.addView(save);
        status=new TextView(this);status.setTextSize(15);status.setTextIsSelectable(true);body.addView(status);
        start.setOnClickListener(v->begin());save.setOnClickListener(v->export());
    }
    @Override public void onResume() {super.onResume();visible=new WeakReference<>(this);refresh();}
    @Override public void onPause() {if(visible.get()==this)visible.clear();super.onPause();}
    private void refresh() {
        status.setText(message);start.setEnabled(!busy);images.setEnabled(!busy);assets.setEnabled(!busy);save.setEnabled(!busy && archive!=null && archive.isFile());
        if(busy)getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
    private static void update(String s) {message=s;MAIN.post(()->{MainActivity a=visible.get();if(a!=null)a.refresh();});}
    private void begin() {
        if(busy)return;busy=true;boolean full=images.isChecked(),withAssets=assets.isChecked();archive=null;
        getSharedPreferences("capture",MODE_PRIVATE).edit().remove("archive").apply();
        update("等待 root 授权…请保持程序在前台。");
        android.content.Context app=getApplicationContext();
        WORK.execute(()->{
            try {File f=Collector.collect(app,full,withAssets,MainActivity::update);archive=f;app.getSharedPreferences("capture",MODE_PRIVATE).edit().putString("archive",f.getPath()).apply();}
            catch(Exception e) {update("采集失败："+e.getMessage());}
            finally {busy=false;MAIN.post(()->{MainActivity a=visible.get();if(a!=null)a.refresh();});}
        });
    }
    private void export() {
        Intent i=new Intent(Intent.ACTION_CREATE_DOCUMENT);i.addCategory(Intent.CATEGORY_OPENABLE);i.setType("application/zip");i.putExtra(Intent.EXTRA_TITLE,archive.getName());startActivityForResult(i,1);
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if(request!=1 || result!=RESULT_OK || data==null || data.getData()==null || archive==null)return;
        Uri uri=data.getData();File source=archive;android.content.ContentResolver resolver=getContentResolver();busy=true;update("正在保存…");
        WORK.execute(()->{
            try(InputStream in=new FileInputStream(source);OutputStream out=resolver.openOutputStream(uri,"w")) {
                if(out==null)throw new IOException("无法写入选定位置");byte[] b=new byte[65536];int n;while((n=in.read(b))!=-1)out.write(b,0,n);update("适配包已保存。把 ZIP 发给负责适配的人即可。");
            }catch(Exception e){update("保存失败："+e.getMessage());}finally{busy=false;MAIN.post(()->{MainActivity a=visible.get();if(a!=null)a.refresh();});}
        });
    }
}
