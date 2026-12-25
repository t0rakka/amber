#version 450
layout(location=0) out vec4 outputColor;
layout(push_constant) uniform Instruments {
    vec2 resolution, center;
    float radius, seconds, speed, peak;
    float fraction, travel, activity, mode;
    vec4 graph;
    uint samples[16];
} pc;

const vec3 primary = vec3(.10,.62,1.65);
const vec3 secondary = vec3(1.34,.33,.06);
#include <amber/meter.glsl>

// Plasma filaments orbit behind the segmented containment ring.
vec3 scene(vec2 p, float aa, bool landing) {
    float r = length(p);
    float a = atan(p.y,p.x+.00001);
    float t = landing ? pc.seconds*.7 : pc.travel;
    vec3 c = vec3(.002,.006,.02) + primary*.06*glow(r-.84,.41);
    vec2 cell = p*95.;
    c += primary*step(.993,hash(floor(cell)))*glow(length(fract(cell)-.5),.10);
    if (r<1.46) {
        float spin = a+.28*t;
        float gate = abs(fract(spin*12./tau)-.5);
        float tooth = abs(fract((a-.08*t)*96./tau)-.5);
        c += primary*(.55*glow(r-.83,aa)+.7*glow(r-.69,.012)+.23*glow(r-.92,.006));
        c += secondary*step(.065,gate)*glow(r-.773,.018)*(.6+.4*sin(3.*spin));
        c += primary*step(.31,tooth)*glow(r-.90,.028);
        c += secondary*glow(gate,.05)*glow(r-.83,.11);
        for(int i=1;i<=5;++i) {
            float k=float(i);
            float w = .51+.085*sin(3.*a+t+k)+.048*sin(7.*a-2.*t+k*2.)+.018*sin(19.*a+k+t);
            c += primary*(.38*glow(r-w,aa*1.5)+.095*glow(r-w,.05));
        }
        c += vec3(.65,1.,1.4)*glow(r,.105)*4.;
        c += primary*glow(p.y,.007)*glow(p.x,.43);
    }
    // Incoming ion trails carry the latest stored/original block ratios.
    if(abs(p.x)>.95 && abs(p.y)<.53) {
        float lane = (p.y+.53)*16.;
        float ratio = landing ? hash(vec2(floor(lane),2.)) : sampleAt(32+int(lane));
        float x = abs(p.x)+t*(.26+ratio*.35)*(pc.mode==2.?-1.:1.);
        c += mix(primary,secondary,ratio)*glow(fract(lane)-.5,.04)
            *pow(fract(x+hash(vec2(floor(lane),0.))),7.)*smoothstep(.95,1.18,abs(p.x));
    }
    return c;
}

vec3 dialDetail(vec2 p, float aa) {
    float r = length(p);
    float a = atan(p.y,p.x+.00001);
    float flux = abs(sin(a*6.+pc.travel*2.));
    return secondary*glow(r-.56,.014)*pow(flux,5.)*(.25+pc.activity)
        + primary*glow(r-.095,.023)*(.52+pc.activity);
}
