package ro.cobrabm.fexdroid;

import android.graphics.*;
import androidx.core.graphics.PathParser;

/** Rasterize once at layout startup. These buttons share the same opacity and input
 * handling as the bitmap controls. The symbol does not change the hit target. */
final class PadSymbols {
    private static final int GOLD=0xffffcb74, LIGHT=0xffffe3a1, ICE=0xff9eeaff;
    private final Bitmap icon=Bitmap.createBitmap(192,192,Bitmap.Config.ARGB_8888);
    private final Canvas c=new Canvas(icon);
    private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);

    static Bitmap make(String key) { return new PadSymbols().draw(key); }
    private void path(String d,int color,float width) {
        p.setShader(null);
        p.setColor(color);
        p.setStyle(width==0 ? Paint.Style.FILL : Paint.Style.STROKE);
        p.setStrokeWidth(width);
        c.drawPath(PathParser.createPathFromPathData(d),p);
    }
    private void axe(boolean recall) {
        c.save();
        c.rotate(recall?-47:-27,96,96);
        c.translate(recall?-3:0,recall?-36:0);
        if(!recall){
            for(int i=0;i<4;i++){
                int y=53+i*12;
                p.setShader(new LinearGradient(42,y,140,y,0x005ebfff,0xffa6f6ff,Shader.TileMode.CLAMP));
                p.setStrokeWidth(i==1?4:2);
                p.setStyle(Paint.Style.STROKE);
                c.drawLine(49,y-32,139,y+4,p);
            }
        }
        path("M22 96 L155 96",0xff502f1e,15);
        path("M22 94 L155 94",0xffb78249,8);
        path("M22 92 L154 92",LIGHT,2);
        for(int i=25;i<90;i+=13)path("M"+i+" 90 l-4 11",GOLD,3);
        String blade="M125 80 Q140 92 115 127 Q139 137 162 128 Q146 87 159 64 Q140 60 113 70 Z";
        path(blade,0xff536676,0);
        path(blade,recall?0x7049d9ff:0x70ebca85,10);
        path(blade,recall?ICE:LIGHT,3);
        path("M127 75 L148 70 L139 90 Z M129 119 L145 101 L151 125 Z M132 95 L142 95",GOLD,2);
        c.restore();
        if(recall){
            path("M50 146 Q100 197 146 133",0xff795631,10);
            path("M50 144 Q100 193 146 131",GOLD,6);
            path("M125 134 L152 118 L151 150 L142 136 Z",LIGHT,0);
        }
    }
    private Bitmap draw(String key) {
        p.setStrokeCap(Paint.Cap.ROUND);p.setStrokeJoin(Paint.Join.ROUND);
        p.setShader(new RadialGradient(84,68,118,0xff263848,0xff0c121a,Shader.TileMode.CLAMP));
        c.drawCircle(96,96,95,p);
        p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(5);
        p.setShader(new LinearGradient(16,12,170,178,new int[]{LIGHT,0xff7a5431,LIGHT,0xff8b633a},null,Shader.TileMode.CLAMP));
        c.drawCircle(96,96,92,p);
        switch(key){
        case "l3":
            // Runner leaning forward, with two motion trails.
            path("M33 76 H62 M26 93 H51 M39 110 H56",ICE,5);
            path("M101 62 L79 100 L111 114 L101 151 M82 99 L61 130 L35 128 M101 62 L73 57 L57 70 M98 69 L122 89 L149 73",0xff845629,19);
            path("M101 62 L79 100 L111 114 L101 151 M82 99 L61 130 L35 128 M101 62 L73 57 L57 70 M98 69 L122 89 L149 73",GOLD,12);
            path("M100 63 L83 95",LIGHT,9);
            p.setStyle(Paint.Style.FILL);p.setColor(LIGHT);c.drawCircle(119,43,14,p);
            break;
        case "r3":
            // Finisher: skull under a red strike marker. Action layout only.
            path("M49 32 L96 46 L143 32 L96 70 Z",0xffff5144,0);
            path("M49 32 L96 46 L143 32 L96 54 Z",0xffffae83,0);
            path("M70 30 L96 19 L122 30 L96 37 Z",0xffff5144,0);
            path("M43 84 L53 63 L65 55 L96 80 L127 55 L139 63 L149 84 L144 108 L149 122 L126 132 L120 153 L106 162 H86 L72 153 L66 132 L43 122 L48 108 Z",GOLD,0);
            path("M43 84 L53 63 L65 55 L96 80 L66 68 L53 89 L48 108 Z M149 84 L139 63 L127 55 L96 80 L126 68 L139 89 L144 108 Z",LIGHT,0);
            path("M43 122 L67 119 L80 134 L79 152 L86 162 L72 153 L66 132 Z M149 122 L125 119 L112 134 L113 152 L106 162 L120 153 L126 132 Z",0xffb7793e,0);
            path("M55 87 L88 101 L84 112 L69 116 L56 106 Z M137 87 L104 101 L108 112 L123 116 L136 106 Z",0xff121c27,0);
            path("M96 110 L106 129 L96 125 L86 129 Z M81 165 L82 136 L89 139 L90 165 Z M102 165 L103 139 L110 136 L111 165 Z",0xff121c27,0);
            path("M62 66 L77 81 L72 81 L82 94 L63 80 L69 80 Z",0xffb7793e,0);
            break;
        case "r1": axe(false); break;
        case "triangle": axe(true); break;
        case "square":
            path("M92 18 L46 95 L92 174",LIGHT,2);
            path("M92 18 C87 41 143 42 133 95 C143 148 87 150 92 174",0xff98612b,9);
            path("M92 18 C87 41 143 42 133 95 C143 148 87 150 92 174 M24 95 H164",GOLD,4);
            path("M147 85 L175 95 L147 105 L152 95 Z",LIGHT,0);
            for(int i=24;i<46;i+=7)path("M"+i+" 89 l6 6 -6 6",GOLD,3);
            break;
        case "touchpad":
            path("M24 48 L89 40 L100 51 L165 43 V137 L105 148 L88 139 L24 147 Z",0xff886138,0);
            path("M29 45 L80 41 L94 52 V137 L79 128 L29 139 Z M100 54 L112 43 L161 47 V135 L113 129 L100 138 Z",0xffdab378,0);
            path("M34 88 L62 57 L88 89 M50 77 L63 85 L70 70 M110 85 L131 55 L154 81 M37 126 L78 98 L40 90 M96 53 V136",0xff694827,4);
            path("M74 49 Q63 80 96 94 T102 138",0xff6493aa,6);
            path("M119 95 l22 22 M141 95 l-22 22",0xff91411e,5);
            break;
        default: throw new IllegalArgumentException(key);
        }
        return icon;
    }
}
