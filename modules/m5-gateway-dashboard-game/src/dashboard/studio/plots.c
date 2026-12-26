/* Geometry, axis labels, gap handling and sample selection for Studio.
 * Read the telemetry ring directly via dash_row. No browser-side history. */
#include "studio.h"
IMPORT(plot_begin) int plot_begin(const char *id);
IMPORT(plot_line) void plot_line(double x, double y, double u, double v, const char *color, int dotted);
IMPORT(plot_text) void plot_text(double x, double y, const char *text, int align);
IMPORT(plot_path) void plot_path(const float *xy, int n, const char *color, int fill, double base);
IMPORT(plot_point) void plot_point(double x, double y, const char *color, const char *tip);
IMPORT(plot_hover) double plot_hover(void);

static const char *const colors[NCOL] = {
    "#ffc477", "#58e4c3", "#ff898e", "#75aaff", "#a999ff", "#ffc477", "#ffbb76"
};
static float xy[MAX_ROWS*2];
static double hover = -1;

static double min(double a,double b) { return a < b ? a : b; }
static double max(double a,double b) { return a > b ? a : b; }

static void append(char *out, const char *text)
{
    while (*out) out++;
    while ((*out++ = *text++)) {}
}

static void format(char *out, double x, int digits)
{
    if (!__builtin_isfinite(x)) { *out = 0; append(out,"—"); return; }
    if (digits < 0) digits = __builtin_floor(x*10+.5) != __builtin_floor(x+.5)*10;
    uj_fmt_fixed(out,40,x,digits);
}

static void reading(const char *id,double v,int digits,const char *prefix,const char *unit)
{
    char buf[96] = "", num[40];
    format(num,v,digits);
    append(buf,prefix); append(buf,num); append(buf,unit);
    ui_text(id,buf);
}

typedef struct {
    double start, span, left, right, top, base, low, high, scale;
} axes;

static double x_at(const axes *a, double t)
{
    return a->left + (t-a->start)/a->span*(a->right-a->left);
}
static double y_at(const axes *a, double v)
{
    return a->base - (v*a->scale-a->low)/(a->high-a->low)*(a->base-a->top);
}

static void draw(const char *id, const int *cols, int count, int first, int n, double end)
{
    int size = plot_begin(id), w = size >> 16, h = size & 65535;
    if (w < 82 || h < 51) return;
    const dash_model *m = dash_model_get();
    int key = cols[0], rpm = key == COL_RPM;
    axes a = {end-m->window_s,m->window_s,39,w-12,8,h-21,1e30,-1e30,rpm ? 1 : .1};
    double t, row[NCOL], distance = 1e30;
    int selected = n-1;
    char label[128], num[40];
    for (int i=first; i<n; ++i) {
        dash_row(i,&t,row);
        double dt = __builtin_fabs(t-hover);
        if (hover >= 0 && dt < distance) { selected=i; distance=dt; }
        for (int k=0; k<count; ++k) {
            double v = row[cols[k]] * a.scale;
            if (!__builtin_isfinite(v)) continue;
            a.low=min(a.low,v); a.high=max(a.high,v);
        }
    }
    if (a.high < a.low) a.high = a.low = 0;
    if (key == COL_ERR) {
        a.high=max(1,__builtin_ceil(max(-a.low,a.high)*1.14));
        a.low=-a.high;
    } else {
        double pad=max(rpm ? 200 : 5, (a.high-a.low)*.16), tick=rpm ? 100 : 1;
        a.high=__builtin_ceil((a.high+pad)/tick)*tick;
        a.low=max(0,__builtin_floor((a.low-pad)/tick)*tick);
    }
    for (int i=0; i<3; ++i) {
        double v = a.low + (a.high-a.low)*i/2, y=y_at(&a,v/a.scale);
        plot_line(a.left,y,a.right,y,"#2a303a",0);
        format(label,v,-1);
        plot_text(a.left-8,y+4,label,1);
    }
    for (int i=0; i<=5; ++i) {
        double dt=a.span*i/5, x=x_at(&a,end-dt);
        plot_line(x,a.top,x,a.base,"#212832",0);
        format(label,-dt,0); append(label,"s");
        plot_text(x,h-3,i ? label : "now", i==5 ? -1 : 0);
    }
    for (int k=0; k<count; ++k) {
        int col = cols[k], points = 0;
        double prev=0;
        for (int i=first; i<n; ++i) {
            dash_row(i,&t,row);
            if (points && (!__builtin_isfinite(row[col]) || t-prev>.5)) {
                plot_path(xy,points,colors[col],!k,a.base);
                points = 0;
            }
            if (!__builtin_isfinite(row[col])) continue;
            xy[2*points] = (float)x_at(&a,t);
            xy[2*points+1] = (float)y_at(&a,row[col]);
            ++points;
            prev=t;
        }
        if (points) plot_path(xy,points,colors[col],!k,a.base);
    }
    const char *marker;
    int lane=0;
    for (int i=0; n && dash_marker(i,&t,&marker); ++i) {
        if (t<a.start || t>end) continue;
        double x=x_at(&a,t);
        plot_line(x,0,x,a.base,"#8492a9",1);
        if (key==COL_FILT) {
            int align = x > w*.5 ? 1 : -1;
            plot_text(x-4*align,13+14*lane,marker,align);
            lane = (lane+1) % (h>110 ? 4 : 2);
        }
    }
    if (selected>=first && dash_row(selected,&t,row) && __builtin_isfinite(row[key])) {
        double x=x_at(&a,t), y=y_at(&a,row[key]);
        label[0]=0;
        if (hover>=0) {
            plot_line(x,a.top,x,a.base,"#758092",0);
            format(label,row[key]*a.scale,-1); append(label,"  −");
            format(num,end-t,1); append(label,num); append(label,"s");
        }
        plot_point(x,y,colors[key],label);
    }
}

void studio_plots(int detailed, int fresh)
{
    static const int height[] = {COL_FILT, COL_TARGET, COL_RAW, COL_MODEL};
    static const int speed[] = {COL_RPM, COL_WANTED};
    static const int error[] = {COL_ERR};
    dash_view view;
    dash_get_view(&view);
    double end=0,row[NCOL],mean=__builtin_nan(""),osc=mean;
    int n=fresh ? view.n_rows : 0, first=0;
    if (n) {
        dash_row(n-1,&end,row);
        dash_stats(&mean,&osc);
        int hi=n;
        while (first<hi) {
            int mid=(first+hi)/2;
            double t,tmp[NCOL];
            dash_row(mid,&t,tmp);
            if (t < end-dash_model_get()->window_s) first=mid+1;
            else hi=mid;
        }
    } else for (int i=0; i<NCOL; ++i) row[i]=mean;
    double fraction=plot_hover();
    hover=fraction<0 ? -1 : end-(1-fraction)*dash_model_get()->window_s;
    reading("height",row[COL_FILT]/10,1,"","");
    reading("target",row[COL_TARGET]/10,-1,"Target "," cm");
    reading("rpm",row[COL_RPM],0,"","");
    reading("wanted",row[COL_WANTED],-1,"Target "," rpm");
    reading("error",row[COL_ERR]/10,1,"","");
    char label[128]="Mean |error| ",num[40],tip[64]="Oscillation ±";
    format(num,mean/10,2); append(label,num); append(label," cm");
    format(num,osc/10,2); append(tip,num); append(tip," cm");
    ui_title("mean",tip);
    if (detailed) { append(label," · "); append(label,tip); }
    ui_text("mean",label);
    ui_title("position",detailed ? "Filtered (mint), target (amber), raw (red), model (blue)" : "Filtered (mint), target (amber)");
    draw("position",height,detailed ? 4 : 2,first,n,end);
    draw("speed",speed,2,first,n,end);
    draw("delta",error,1,first,n,end);
}
