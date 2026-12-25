#version 450
layout(location=0) out vec4 outputColor;
layout(push_constant) uniform Instruments {
    vec2 resolution, center;
    float radius, seconds, speed, peak;
    float fraction, travel, activity, mode;
    vec4 graph;
    uint samples[16];
} pc;

const vec3 primary = vec3(1.48,.045,.52);
const vec3 secondary = vec3(.07,.82,1.38);
#include <amber/meter.glsl>

// A striped sun behind a layered skyline. Road motion follows throughput.
vec3 scene(vec2 p, float aa, bool landing) {
    float t = landing ? pc.seconds*.6 : pc.travel;
    float horizon = .24;
    float d = p.y-horizon;
    vec3 c = vec3(.012,.002,.048);
    if(d<0.) {
        float r = length(p+vec2(0.,.20));
        c += primary*.45*glow(r-.59,.29);
        vec2 star = p*62.;
        c += vec3(.72,.58,1.)*step(.985,hash(floor(star)))*glow(length(fract(star)-.5),.095);
        float stripe = smoothstep(.0,.04,fract((p.y+.8)*17.)-max(0.,p.y+.32)*.92);
        vec3 sun = mix(vec3(1.7,.76,.10),primary,smoothstep(-.77,.15,p.y));
        c += sun*stripe*(1.-smoothstep(.59,.59+aa,r));
        for(int i=0;i<3;i++) {
            float k = float(i);
            float x = abs(p.x)*(13.-k*2.)+k*32.+t*.075*(k+1.);
            float n = hash(vec2(floor(x),k));
            float h = (.11+.57*n)*smoothstep(.13,.96,abs(p.x))*(1.-.26*k);
            if(-d<h) {
                c = vec3(.012,.002,.04)+primary*.085*(2.-k);
                c += secondary*glow(d+h,aa)*.55;
                vec2 pane = vec2(x*5.,d*72.);
                c += mix(primary,secondary,n)*step(.81,hash(floor(pane)))
                    *step(fract(pane.x),.38)*step(fract(pane.y),.4)*.47;
            }
        }
    } else {
        float z = 1./(.035+d);
        float road = z - .84*t*(pc.mode==2.?-1.:1.);
        float lane = p.x*z*1.6;
        float along = abs(fract(lane+.5)-.5);
        float across = abs(fract(road+.5)-.5);
        float fade = smoothstep(.02,.26,d);
        c += secondary*fade*glow(along,.011*z);
        c += primary*fade*glow(across,.007*z*z);
        float ratio = landing ? .6 : sampleAt(32+int(mod(floor(road),32.)));
        c += primary*glow(abs(p.x)-d*1.7,.018)*(.72+ratio);
        c += primary*.16*glow(p.x,.27)*glow(d,.38);
    }
    return c + vec3(1.,.35,.67)*glow(d,.013);
}

vec3 dialDetail(vec2 p, float aa) {
    float r = length(p);
    float bands = step(.36,fract((p.y+.6)*23.));
    return mix(vec3(1.,.51,.06),primary,smoothstep(-.55,.0,p.y))
        * bands*.32*smoothstep(.02,.12,-p.y)*(1.-smoothstep(.54,.54+aa,r));
}
