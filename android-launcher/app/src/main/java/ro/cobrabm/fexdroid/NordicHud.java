package ro.cobrabm.fexdroid;

import android.app.ActivityManager;
import android.content.*;
import android.graphics.*;
import android.os.*;
import android.view.*;
import com.gow3.android.R;
import java.util.concurrent.*;

final class NordicHud extends View {
    private Bitmap art, fgArt;
    private static final int[] HUD_ART={R.drawable.nordic_hud0,R.drawable.nordic_hud1,R.drawable.nordic_hud2};
    private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
    private final RectF bounds=new RectF(), artBounds=new RectF(), fgHitBounds=new RectF(), fgBounds=new RectF(0,104,84,188);
    private final SharedPreferences prefs;
    private int mode=3,corner=1,percent=100;
    private float customX,customY,offsetX,offsetY;
    private ScheduledExecutorService sampler;
    private int fgFactor=1, sourceFps=-1, presentedFps=-1;
    private int fps=-1,cpu=-1,gpu=-1,ram=-1;
    private String battery="—";
    private static final int ICE=0xff9ce6fb,GOLD=0xffedcd91,WHITE=0xfffbf6e6;
    NordicHud(Context c){
        super(c);prefs=c.getSharedPreferences("gow3",0);
    }
    int current(){return mode;}
    void setFrameMultiplier(int multiplier) {
        int next=Math.max(1,Math.min(4,multiplier));
        if(next==fgFactor)return;
        fgFactor=next;
        if(next>1 && fgArt==null) fgArt=BitmapFactory.decodeResource(getResources(),HUD_ART[2]);
        presentedFps=-1;
        invalidate();
    }
    void configure(int m,String anchor,String scale){
        stop();
        int next=m>=0&&m<=3?m:0;
        if(next!=mode || art==null) art=next==3?null:BitmapFactory.decodeResource(getResources(),HUD_ART[next]);
        mode=next;
        bounds.setEmpty();artBounds.setEmpty();fgHitBounds.setEmpty();
        corner="0".equals(anchor)?0:"4".equals(anchor)?4:1;
        percent=100;
        try{percent=Math.min(300,Math.max(50,Integer.parseInt(scale)));}catch(NumberFormatException ignored){}
        customX=prefs.getInt("hud_corner",-1)==corner?prefs.getFloat("hud_x",-1):-1;
        customY=prefs.getFloat("hud_y",0);
        setVisibility(mode==3?GONE:VISIBLE);
        if(isAttachedToWindow()&&getWindowVisibility()==VISIBLE)start();
        invalidate();
    }
    private void stop(){if(sampler!=null)sampler.shutdownNow();sampler=null;}
    private void start(){
        if(mode==3||sampler!=null)return;
        final int format=mode;
        final ScheduledExecutorService worker=Executors.newSingleThreadScheduledExecutor();
        sampler=worker;
        worker.scheduleWithFixedDelay(new Runnable(){
            final long[] rates=new long[3];
            long last=-1,lastOutput=-1,stamp,previousTicks=-1,previousTime;
            long[] prior;
            String[] paths;
            String processFile;
            int nextScan;
            private int processUsage(){
                String line=processFile==null?null:PerfHudMetrics.readFirstLine(processFile);
                if(!PerfHudMetrics.GAME_COMM.equals(PerfHudMetrics.procComm(line))){
                    previousTicks=-1;processFile=null;
                    if(nextScan-->0)return -1;
                    nextScan=5;
                    String[] ids=new java.io.File("/proc").list();
                    if(ids==null)return -1;
                    for(String pid:ids){
                        if(pid.isEmpty() || !Character.isDigit(pid.charAt(0)))continue;
                        String path="/proc/"+pid+"/stat";
                        line=PerfHudMetrics.readFirstLine(path);
                        if(!PerfHudMetrics.GAME_COMM.equals(PerfHudMetrics.procComm(line)))continue;
                        long[] fields=PerfHudMetrics.procStatFields(line);
                        if(fields!=null && fields[0]==android.os.Process.myPid()){processFile=path;break;}
                    }
                    if(processFile==null)return -1;
                }
                long[] fields=PerfHudMetrics.procStatFields(line);
                if(fields==null)return -1;
                long time=System.nanoTime();
                int value=PerfHudMetrics.processCpuUsage(previousTicks,fields[1],previousTime,time,
                    Runtime.getRuntime().availableProcessors());
                previousTicks=fields[1];previousTime=time;
                return value;
            }
            @Override public void run(){
                boolean gow18="com.daedalus.gow2018".equals(getContext().getPackageName());
                if(gow18) Gow3Present.rates(rates);
                long frames=gow18?rates[0]:DisplayBridge.directFrames(),now=SystemClock.elapsedRealtime();
                final int f=last<0||last>frames||now<=stamp?-1:Math.round(1000f*(frames-last)/(now-stamp));
                final int output=lastOutput<0||rates[1]<lastOutput||now<=stamp?-1:Math.round(1000f*(rates[1]-lastOutput)/(now-stamp));
                final int shown=gow18 && lastOutput>=0 && rates[1]>=lastOutput && f>=0
                    ? PerfHudMetrics.displayFps(f,output) : f;
                lastOutput=rates[1];last=frames;stamp=now;
                int c=-1,g=-1,r=-1;String t="—";
                if(format!=2)try{
                    long[] next=PerfHudMetrics.cpuTotals(PerfHudMetrics.readFirstLine("/proc/stat"));
                    c=next==null?processUsage():PerfHudMetrics.cpuUsage(prior,next);prior=next;
                    if(paths==null)paths=PerfHudMetrics.discoverGpuPaths(PerfHudMetrics.DEFAULT_GPU_PATHS,PerfHudMetrics.SCAN_ROOTS);
                    for(String path:paths){
                        String v=PerfHudMetrics.readFirstLine(path);
                        g=path.endsWith("/gpubusy")?PerfHudMetrics.gpuBusyRatio(v):
                            path.endsWith("/mtk_mali/utilization")?PerfHudMetrics.mtkActive(v):PerfHudMetrics.parsePercent(v);
                        if(g>=0)break;
                    }
                }catch(RuntimeException ignored){}
                if(format==1)try{
                    ActivityManager.MemoryInfo mem=new ActivityManager.MemoryInfo();
                    getContext().getSystemService(ActivityManager.class).getMemoryInfo(mem);
                    if(mem.totalMem>0)r=Math.round(100f*(mem.totalMem-mem.availMem)/mem.totalMem);
                    Intent info=getContext().registerReceiver(null,new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                    if(info!=null&&info.hasExtra(BatteryManager.EXTRA_TEMPERATURE))
                        t=Math.round(info.getIntExtra(BatteryManager.EXTRA_TEMPERATURE,0)/10f)+" °C";
                }catch(RuntimeException ignored){}
                final int cp=c,gp=g,rp=r;final String temp=t;
                post(()->{if(worker==sampler){fps=shown;sourceFps=f;presentedFps=gow18?output:-1;cpu=cp;gpu=gp;ram=rp;battery=temp;invalidate();}});
            }
        },0,1000,TimeUnit.MILLISECONDS);
    }
    @Override protected void onWindowVisibilityChanged(int v){
        super.onWindowVisibilityChanged(v);if(v==VISIBLE)start();else stop();
    }
    @Override protected void onDetachedFromWindow(){stop();super.onDetachedFromWindow();}
    private void label(String t,float x,float y,int color,float size,Paint.Align align){
        p.setTextAlign(align);p.setTextSize(size);p.setColor(color);c.drawText(t,x,y,p);
    }
    private Canvas c;
    private String pct(int n){return n<0?"—":n+"%";}
    @Override protected void onDraw(Canvas canvas){
        if(mode==3)return;
        c=canvas;
        int baseWidth=mode==1?365:mode==0?220:84;
        int width=baseWidth;
        boolean fg=fgFactor>1 && fgArt!=null;
        int height=fg?188:84;
        float s=Math.min(getWidth()/1280f,getHeight()/576f)*percent/100;
        s=Math.min(s,Math.min(getWidth()/(width+32f),getHeight()/(height+12f)));
        float free=getWidth()-width*s,vert=getHeight()-height*s;
        float x=customX>=0?customX*free:corner==0?16*s:corner==4?free/2:free-16*s;
        float y=customX>=0?customY*vert:6*s;
        bounds.set(x,y,x+baseWidth*s,y+height*s);
        artBounds.set(x,y,x+baseWidth*s,y+84*s);
        if(fg)fgHitBounds.set(x,y+84*s,x+84*s,y+height*s);else fgHitBounds.setEmpty();
        p.setAlpha(255);
        canvas.drawBitmap(art,null,artBounds,p);
        canvas.save();canvas.translate(x,y);canvas.scale(s,s);
        p.setTypeface(Typeface.create(Typeface.SERIF,Typeface.BOLD));
        int top=fg?sourceFps:fps;
        label(top<0?"—":""+top,42,49,WHITE,top>=100?24:31,Paint.Align.CENTER);
        p.setTypeface(Typeface.DEFAULT_BOLD);label("FPS",42,63,GOLD,10,Paint.Align.CENTER);
        if(mode!=2){
            for(int i=0;i<2;i++){
                int n=i==0?gpu:cpu,y0=35+24*i,col=i==0?ICE:GOLD;
                label(i==0?"GPU":"CPU",86,y0,col,12,Paint.Align.LEFT);
                label(pct(n),157,y0,WHITE,15,Paint.Align.RIGHT);
                for(int j=0;j<6;j++){p.setColor(j<Math.round(n*.06f)?col:0xff42515a);
                    p.setStrokeWidth(3);canvas.drawLine(162+j*5,y0,164+j*5,y0-10,p);}
            }
            if(mode==1){
                label("RAM",211,35,ICE,12,Paint.Align.LEFT);label(pct(ram),330,35,WHITE,15,Paint.Align.RIGHT);
                label(UiText.get(getContext(),"Battery").toUpperCase(java.util.Locale.ROOT),211,59,GOLD,11,Paint.Align.LEFT);
                label(battery,330,59,WHITE,14,Paint.Align.RIGHT);
            }
        }
        if(fg){
            p.setAlpha(255);
            canvas.drawBitmap(fgArt,null,fgBounds,p);
            p.setTypeface(Typeface.DEFAULT_BOLD);
            label("×"+fgFactor,42,98,GOLD,15,Paint.Align.CENTER);
            p.setTypeface(Typeface.create(Typeface.SERIF,Typeface.BOLD));
            label(presentedFps<0?"—":""+presentedFps,42,153,WHITE,
                presentedFps>=100?24:31,Paint.Align.CENTER);
            p.setTypeface(Typeface.DEFAULT_BOLD);
            label("FPS",42,167,GOLD,10,Paint.Align.CENTER);
        }
        canvas.restore();c=null;
    }
    @Override public boolean onTouchEvent(MotionEvent e){
        if(e.getActionMasked()==MotionEvent.ACTION_DOWN){
            if(!artBounds.contains(e.getX(),e.getY()) && !fgHitBounds.contains(e.getX(),e.getY()))return false;
            offsetX=e.getX()-bounds.left;offsetY=e.getY()-bounds.top;
        }else if(e.getActionMasked()==MotionEvent.ACTION_MOVE){
            customX=Math.max(0,Math.min(1,(e.getX()-offsetX)/Math.max(1,getWidth()-bounds.width())));
            customY=Math.max(0,Math.min(1,(e.getY()-offsetY)/Math.max(1,getHeight()-bounds.height())));
            invalidate();
        }else if(e.getActionMasked()==MotionEvent.ACTION_UP&&customX>=0)
            prefs.edit().putFloat("hud_x",customX).putFloat("hud_y",customY).putInt("hud_corner",corner).apply();
        return true;
    }
}
