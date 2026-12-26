/* Camera overlay for M4's unchanged WebGL twin. Distances are millimetres.
 * The host passes M4's smoothed centre and uploads this column-major matrix. */
#include "studio.h"

IMPORT(js_sin) double js_sin(double x);
IMPORT(js_cos) double js_cos(double x);
IMPORT(js_exp) double js_exp(double x);
IMPORT(scale_tick) void scale_tick(int cm, double y);
IMPORT(scale_ball) void scale_ball(double x, double y, const char *height);

static double yaw=.28, pitch=.095, zoom=1;
static int follow;
static float projection[19]; /* 4x4 clip transform, then eye position */

static double clamp(double x,double lo,double hi) { return x<lo ? lo : x>hi ? hi : x; }
EXPORT(camera_drag) void camera_drag(double dx,double dy)
{
    yaw -= dx*.007;
    pitch = clamp(pitch + dy*.006,-1.25,1.25);
}
EXPORT(camera_zoom) void camera_zoom(double wheel, int step)
{
    double f=step ? (step>0 ? 1.18 : 1/1.18) : js_exp(-clamp(wheel,-160,160)*.0015);
    zoom=clamp(zoom*f,.65,3.6);
}
EXPORT(camera_view) void camera_view(int mode)
{
    if (mode==2) { yaw=.28; pitch=.095; }
    else follow=mode<0 ? !follow : mode;
    zoom=1;
    ui_pressed("full",!follow);
    ui_pressed("follow",follow);
}
EXPORT(camera_matrix) const float *camera_matrix(double w,double h,double focus)
{
    double sy=js_sin(yaw),cy=js_cos(yaw),sp=js_sin(pitch),cp=js_cos(pitch);
    const double basis[3][3]={{cy,0,-sy},{-sp*sy,cp,-sp*cy},{cp*sy,sp,cp*cy}};
    double aim[3]={follow ? 35 : 62,follow ? focus : 427,0};
    double span=follow ? 485 : 1630, width=(follow ? 340 : 800)*h/w;
    const double distance=3000, near=100, far=12000;
    double focal=2*distance*zoom/(span>width ? span : width);
    double factors[4]={focal*h/w,focal,(near+far)/(near-far),-1};
    for (int col=0; col<3; ++col) {
        aim[col] += distance*basis[2][col];
        projection[16+col]=(float)aim[col];
    }
    for (int row=0; row<4; ++row) {
        const double *v=basis[row==3 ? 2 : row];
        double dot=0;
        for (int col=0; col<3; ++col) {
            projection[4*col+row]=(float)(v[col]*factors[row]);
            dot+=v[col]*aim[col];
        }
        projection[12+row]=(float)(-dot*factors[row]);
    }
    projection[14]+=(float)(2*near*far/(near-far));
    return projection;
}

static double screen_y(double h, double mm)
{
    return h*.5*(1-(projection[5]*mm+projection[13])/(projection[7]*mm+projection[15]));
}
EXPORT(camera_scale) void camera_scale(double w, double h, double ball, int visible)
{
    double y=screen_y(h,ball);
    for (int cm=0; cm<=100; cm+=5) {
        double t=screen_y(h,cm*10);
        if (t>=57 && t<=h-48 && (!visible || __builtin_fabs(t-y)>=18)) scale_tick(cm,t);
    }
    if (!visible || y<52 || y>h-42) return;
    double x=w*.5*(1+(projection[4]*ball+projection[12])/(projection[7]*ball+projection[15]));
    if (x<90) return;
    char label[48];
    int n=uj_fmt_fixed(label,40,ball/10,1);
    label[n++]=' '; label[n++]='c'; label[n++]='m'; label[n]=0;
    scale_ball(x,y,label);
}
