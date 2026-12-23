#version 450
layout(location=0) out vec4 outputColor;
layout(push_constant) uniform Instruments {
    vec2 resolution, center;
    float radius, seconds, speed, peak;
    float fraction, travel, activity, mode;
    vec4 graph;
    uint samples[16];
} pc;

const float pi = 3.14159265;
const vec3 gold = vec3(1.0, .30, .024);
const vec3 ice = vec3(.022, .62, .96);
const vec3 hot = vec3(1.45, .90, .32);
const vec3 steel = vec3(.09, .19, .23);

float dataAt(int i) {
    return float((pc.samples[i/4] >> ((i%4)*8)) & 255u)/255.;
}
float glow(float d, float w) {
    return exp2(-abs(d)/w);
}
float stroke(float d,float w,float aa) {
    return 1.-smoothstep(w,w+aa,abs(d));
}
float grid(vec2 p,float stepSize) {
    vec2 d = abs(fract(p/stepSize+.5)-.5)*stepSize;
    return stroke(min(d.x,d.y),.1,1.);
}
float hash(vec2 p) {
    vec3 q = fract(p.xyx * vec3(.1031,.1030,.0973));
    q += dot(q,q.yzx+33.33);
    return fract((q.x+q.y)*q.z);
}

// A transparent, faceted block seen in isometric projection.
vec3 crystal(vec2 p, vec3 tint, float ratio, float aa) {
    float x = abs(p.x);
    float h = .07 + .47 * ratio;
    float roof = x*.52;
    float d = max(x-.84,abs(p.y)+roof-h-.44);
    float edge = min(abs(d), min(abs(p.y+h-.44+roof),max(x,-p.y-h+.44)));
    float inside = 1.-smoothstep(-aa,aa,d);
    float light = p.y < -h+.44-roof ? .49 : p.x < 0. ? .11 : .24;
    return tint * (inside * (light + .22*glow(edge,.14)+.82*stroke(edge,.014,aa))
                + .42*glow(d,.06) + .08*glow(d,.29));
}

vec3 conveyors(vec2 p, float aa) {
    bool right = p.x>0.;
    vec3 tint = right ? gold : ice;
    float y = p.y / (.855 + min(abs(p.x),2.3)*.07);
    float row = round(y/.191);
    if(abs(row)>2.) return vec3(0);
    float v = y-row*.191;
    float x = abs(p.x);
    float seed = hash(vec2(row,7));
    float path = (p.x-1.08*sign(p.x))/.24 - pc.travel*(.8+.35*seed) + seed;
    float cell = floor(path);
    float u = fract(path)-.5;
    float ratio = dataAt(32+int(mod(cell+row*7.,32.)));
    bool compressed = pc.mode==2. ? !right : right;
    float size = compressed ? ratio : 1.;
    float pulse = glow(v,.013) * (.13+.54*glow(u,.17));
    vec3 rail = tint * (pulse + .18*stroke(abs(v)-.078,.001,aa)*step(.32,fract(x*23.)));
    vec3 cube = crystal(vec2(u*.24,v)/.068,tint,size,aa/.068);
    vec3 trail = tint * glow(v,.031)*(.5-u)*.13;
    float flare = glow(x-1.10,.09)*glow(v,.038);
    return (rail + (cube + trail + tint*flare)*(.12+.88*pc.activity))
        * smoothstep(.83,1.08,x) * (1.-smoothstep(.41,.5,abs(p.y)));
}

vec3 dial(vec2 p,float aa) {
    float r=length(p);
    float a=atan(p.x,-p.y);
    float t=.5+a/(1.5*pi);
    float sweep = step(0.,t)*step(t,1.);
    float edge = r-1.;
    float turn = fract(a/(2.*pi)+1.);
    float tick = abs(fract(t*100.+.5)-.5);
    float major = abs(fract(t*10.+.5)-.5);
    float lit = 1.-smoothstep(pc.speed,pc.speed+.002,t);
    vec3 face = vec3(.004,.012,.020)+steel*.17*glow(edge,.13);
    face += steel*.10*glow(r-.56,.1);
    face += gold*.048*glow(r-.83,.14)*lit*sweep;
    face += steel*.12*glow(r-.54,.012);
    face += ice*.12*stroke(r-.49,.002,aa)*step(.86,fract(turn*50.))*step(p.y,0.);
    face += gold*.28*stroke(r-.925,.004,aa)*step(.90,fract(turn*18.));
    // Reflections on the curved bezel.
    float spec=pow(abs(cos(a-.94)),22.);
    face += (steel+vec3(spec))*(.46*stroke(r-.957,.008,aa)+.12*glow(r-.95,.043));
    face += steel*(stroke(r-.92,.002,aa)+.42*stroke(r-.60,.002,aa));
    face += steel*.28*stroke(r-.57,.003,aa)*step(.45,fract(turn*120.));
    face += ice*(.09+.91*step(turn,pc.fraction))*(stroke(edge,.005,aa)+.35*glow(edge,.022));
    face += ice*.45*stroke(r-1.038,.009,aa)*step(.85,fract(turn*160.));
    face += gold*.95*stroke(r-1.067,.006,aa)*step(.78,fract(6.*turn+.11));
    if(sweep>0.) {
        vec3 tint=mix(steel*.65,gold,lit);
        face+= tint*(stroke(r-.876,.018,aa)+.42*glow(r-.876,.036));
        face+= mix(steel,hot,lit)*stroke(tick,.045,aa*19.)*stroke(r-.803,.028,aa);
        face+= vec3(.85,.89,.92)*stroke(major,.011,aa*2.)*stroke(r-.795,.052,aa);
        face+= ice*stroke(t-pc.peak,.003,aa*.24)*stroke(r-.885,.034,aa);
    }
    // Tapered needle and illuminated spindle.
    float angle=(pc.speed-.5)*1.5*pi;
    vec2 dir=vec2(sin(angle),-cos(angle));
    float along=dot(p,dir);
    float d=length(p-dir*clamp(along,-.11,.865));
    float gap = .14+.86*smoothstep(.018,.064,abs(r-.695));
    face+=gap*(gold*glow(d,.023)*1.32+hot*stroke(d,.015-.013*along,aa));
    face=mix(face,vec3(.015,.023,.032),1.-smoothstep(.064,.066+aa,r));
    face+=hot*stroke(r-.061,.004,aa)+gold*.6*glow(r-.06,.017);
    face+=ice*glow(r,.016);
    return face;
}

void main() {
    vec2 pixel=gl_FragCoord.xy;
    vec2 uv=pixel/pc.resolution;
    vec2 q=pixel-pc.center;
    float unit=max(pc.resolution.y/800.,.8);
    vec3 c=vec3(.002,.005,.011);
    c+=ice*.034*glow(length((uv-vec2(.02,.42))*vec2(1.4,1)),.21);
    c+=gold*.042*glow(length((uv-vec2(.93,.55))*vec2(1.3,1)),.23);
    c+=steel*(.033*grid(q,32.*unit)+.038*grid(q,160.*unit));
    vec2 dots=abs(fract(q/(80.*unit)+.5)-.5)*80.;
    c+=steel*.48*stroke(length(dots),.72,.7);
    if(pc.radius>0.) {
        vec2 p=q/pc.radius;
        float aa=1./pc.radius;
        float r=length(p);
        if(pc.mode>0. && r>.99 && abs(p.y)<.85)
            c+=conveyors(p,aa);
        c+=gold*.09*glow(r-1.,.12);
        if(r<1.12) c=mix(c,dial(p,aa),1.-smoothstep(1.08,1.12,r));
        // Animated sweeps over the outer glass.
        if(r>.96 && r<1.2) {
            float a=atan(p.y,p.x);
            c+=gold*glow(r-1.055,.009)*pow(max(0.,cos(a-pc.seconds*1.9)),18.)*pc.activity;
        }
    } else {
        float diameter=min(pc.resolution.y,pc.resolution.x*.565);
        vec2 p=(pixel-vec2(pc.resolution.x*.793,pc.resolution.y*.504))/diameter;
        float r=length(p), a=atan(p.y,p.x);
        c+=gold*(.13*glow(r-.34,.004)+.38*glow(r-.307,.003)*step(.84,fract(a*24.)));
        c+=ice*.21*glow(r-.323,.002)*step(.53,fract(a*1.91-pc.seconds*.18));
        float spin=pc.seconds*.32;
        c+=gold*.21*glow(r-.269,.002)*step(.63,fract(a*1.91+spin));
        c+=ice*.40*glow(r-.30,.008)*pow(max(0.,cos(a+spin*2.)),26.);
        c+=gold*.32*glow(r-.365,.002)*step(.72,fract(a*12.73));
        c+=gold*.08*glow(r,.18);
        c+=crystal(p/.185,gold,.82,.006)*.54;
        c+=crystal(p/.107,gold,.82,.01)*.45;
        c+=ice*.22*glow(p.y-.151*sin(spin*4.),.003)*step(r,.223);
    }
    if(pc.graph.z>0.) {
        vec2 g=(pixel-pc.graph.xy)/pc.graph.zw;
        if(all(greaterThanEqual(g,vec2(0))) && all(lessThan(g,vec2(1)))) {
            float x=g.x*31.;
            int i=min(30,int(x));
            float y=mix(dataAt(i),dataAt(i+1),fract(x));
            float d=(g.y-.94+.87*y)*pc.graph.w;
            c+=ice*(.08*grid(g*vec2(640,128),32.)+.14*step(0.,d)*y);
            c+=ice*(stroke(d,unit,unit)+.54*glow(d,3.*unit));
        }
    }
    c*=1.-.36*dot(uv-.5,uv-.5);
    outputColor=vec4(c,1);
}
