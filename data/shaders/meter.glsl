
// Modes: landing -2, report -1, setup 0, compress 1, extract 2, verify 3.
const float tau = 6.2831853;
float glow(float d, float w) { return exp2(-abs(d)/w); }
float hash(vec2 p) {
    vec3 q = fract(p.xyx * vec3(.1031,.1030,.0973));
    q += dot(q,q.yzx+33.33);
    return fract((q.x+q.y)*q.z);
}
float sampleAt(int i) {
    i = clamp(i,0,63);
    return float((pc.samples[i/4] >> ((i%4)*8)) & 255u)/255.;
}

// Leave the numeric scale and readout clear. Peak and job completion
// are independent of the smoothed speed pointer.
vec3 meter(vec2 p, float aa, vec3 ink, vec3 light) {
    float r = length(p);
    float t = atan(p.x,-p.y+.00001)/(tau*.75)+.5;
    float lit = step(t,pc.speed);
    float mark = abs(fract(t*50.+.5)-.5);
    float major = step(abs(fract(t*10.+.5)-.5),.016);
    vec3 c = ink * (.13 + .87*lit);
    vec3 rim = light * glow(r-1.04,aa*1.6) * (.09+.76*step(fract(t*.75+.125),pc.fraction));
    if (t<0. || t>1.) return rim;
    rim += c * (glow(r-.95,.035)*.42 + step(.075,mark)*glow(r-.94,.014));
    rim += mix(c,light,.35)*step(mark,.065)*step(.855-.05*major,r)*step(r,.91);
    rim += light*glow(t-pc.peak,.003)*glow(r-.99,.03);
    rim += ink*glow(t-pc.speed,.009)*glow(r-.925,.08)*1.8;
    rim += light*glow(t-pc.speed,aa*.34)*smoothstep(.20,.45,r)*step(r,.60);
    return rim;
}
vec3 scene(vec2 p, float aa, bool landing);
vec3 dialDetail(vec2 p, float aa);
void main() {
    bool landing = pc.mode == -2.;
    vec2 pixel = gl_FragCoord.xy;
    float scale = min(pc.resolution.x*.40,pc.resolution.y*.39);
    vec2 center = pc.resolution*vec2(.5,.43);
    if (!landing) {
        scale = pc.radius>0. ? pc.radius : min(pc.resolution.x,pc.resolution.y)*.32;
        center = pc.radius>0. ? pc.center : pc.resolution*vec2(.79,.5);
    }
    vec2 p = (pixel-center)/max(scale,1.);
    float aa = 1./max(scale,1.);
    vec3 c = scene(p,aa,landing);
    if (!landing) {
        if (pc.radius>0.) {
            float r = length(p);
            c *= mix(.065,.65,smoothstep(.78,1.10,r));
            if (r<1.) c += dialDetail(p,aa);
            c += meter(p,aa,primary,secondary);
        } else c *= .24;
    }
    if (pc.graph.z>0.) {
        vec2 g = (pixel-pc.graph.xy)/pc.graph.zw;
        if (all(greaterThanEqual(g,vec2(0))) && all(lessThan(g,vec2(1)))) {
            // The shared compute pass draws the trace after compositing.
            vec2 grid=abs(fract(g*vec2(16,4)+.5)-.5);
            c=c*.035+secondary*(.008+.026*glow(min(grid.x,grid.y),.035));
        }
    }
    outputColor = vec4(c,1);
}
