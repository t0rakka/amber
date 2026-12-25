#version 450
layout(location=0) out vec4 outputColor;
layout(push_constant) uniform Instruments {
    vec2 resolution, center;
    float radius, seconds, speed, peak;
    float fraction, travel, activity, mode;
    vec4 graph;
    uint samples[16];
} pc;

const vec3 blue = vec3(.015,.29,1.8);
const vec3 ice = vec3(.32,1.42,2.4);
float halo(float d,float w) { return exp2(-abs(d)/w); }
layout(set=0,binding=0) uniform sampler2D layers[2];
mat2 rotate(float a) { return mat2(cos(a),sin(a),-sin(a),cos(a)); }

float hash(vec2 p) {
    vec3 h=fract(p.xyx*vec3(.1031,.1030,.0973));
    h+=dot(h,h.yzx+33.33);
    return fract((h.x+h.y)*h.z);
}

// Lock the broken edges to the rotating material so they never boil in place.
float noise(vec2 p) {
    vec2 i=floor(p), f=fract(p);
    f=f*f*(3.-2.*f);
    return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),
               mix(hash(i+vec2(0,1)),hash(i+1.),f.x),f.y);
}
float fringe(vec2 p) {
    return .44*(noise(p*3.7)-.5)+.22*(noise(p*11.3)-.5)
          +.105*(noise(p*32.)-.5)+.046*(noise(p*106.)-.5);
}

vec3 sky(vec2 p) {
    // Project both rotating layers onto the same inclined plane.
    vec2 plane=rotate(.36)*p*vec2(.94,1.28);
    vec2 disc=rotate(-.008*pc.seconds)*plane;
    vec2 uv=vec2(.626,.523)+disc*.336;
    vec3 photo=texture(layers[0],uv).rgb;
    vec2 border=min(uv,1.-uv);
    float crop=smoothstep(.002,.085,min(border.x,border.y));
    float r=length(plane);
    float edge=crop*(1.-smoothstep(.72,1.36,r+fringe(disc)));

    vec2 q=rotate(-.0046*pc.seconds+.34)*plane;
    float a=atan(q.y,q.x+.00001)+2.32*log(.26+r);
    float arms=smoothstep(-.76,.85,cos(2.*a+.32*sin(3.*a+r)));
    vec2 detailUV=vec2(.50,.5)+q*vec2(.16,.32);
    vec3 gas=texture(layers[1],detailUV).rgb;
    const vec3 weights=vec3(.2126,.7152,.0722);
    float luma=dot(gas,weights);
    gas=mix(vec3(luma),gas,.47);
    float mask=(1.-smoothstep(.67,1.47,r+fringe(q+17.)+.22*(1.-arms)))
              *(.06+.94*arms)*smoothstep(0.,.15,min(detailUV.y,1.-detailUV.y));

    // Suppress the diffuse pedestal while keeping the nucleus luminous.
    float stellar=dot(photo,weights);
    vec3 light=photo*edge*(.47+.61*smoothstep(.07,.94,stellar));
    light+=gas*mask*(.13+.34*smoothstep(.22,.85,luma));

    // Compare each peak to its local neighbourhood. Independent rotation
    // brings stellar points through bright filaments without a blink timer.
    float local=dot(texture(layers[0],uv,2.6).rgb,weights);
    float cloud=dot(texture(layers[1],detailUV,2.8).rgb,weights);
    float star=smoothstep(.014,.29,stellar-local);
    float filament=smoothstep(.012,.19,luma-cloud);
    float overlap=star*(.32*smoothstep(.10,.64,luma)+1.85*filament)
                 +.42*filament*smoothstep(.09,.60,stellar);
    light+=edge*mask*smoothstep(.08,.27,r)*overlap*vec3(1.48,1.78,2.24);
    return light;
}

float sampleAt(int i) {
    return float((pc.samples[i/4] >> ((i%4)*8)) & 255u)/255.;
}
vec3 pulse(vec2 uv,vec2 size) {
    float w=max(1.,size.y*.009);
    vec2 spacing=vec2(1./8.,.87/4.);
    vec2 grid=abs(fract((uv-vec2(0,.07))/spacing+.5)-.5)*size*spacing;
    vec3 c=blue*(.025+.085*halo(min(grid.x,grid.y),.7*w));
    return c;
}
void main() {
    bool landing=pc.mode==-2.;
    vec2 pixel=gl_FragCoord.xy;
    float scale=max(1.,min(pc.resolution.x*.315,pc.resolution.y*.445));
    vec2 center=pc.resolution*(landing?vec2(.5,.43):vec2(.73,.45));
    vec3 c=sky((pixel-center)/scale);
    // Keep the drop screen at full HDR intensity. Lower exposure behind UI.
    if(!landing) c*=pc.mode==0.?.17:.075;
    if(pc.radius>0.) {
        vec2 p=(pixel-pc.center)/pc.radius;
        c*=.14+.86*smoothstep(1.,1.4,max(abs(p.x),abs(p.y)));
        vec2 uv=(p-vec2(-.66,.04))/vec2(1.66,.70);
        if(all(greaterThanEqual(uv,vec2(0))) && all(lessThan(uv,vec2(1))))
            c+=pulse(uv,vec2(1.66,.70)*pc.radius);
    }
    if(pc.graph.z>0.) {
        vec2 g=(pixel-pc.graph.xy)/pc.graph.zw;
        if(all(greaterThanEqual(g,vec2(0))) && all(lessThan(g,vec2(1)))) {
            if(pc.radius>0.) {
                bool compress=pc.mode==1.;
                float column=g.x*32.;
                float value=sampleAt(compress?63-int(column):int(column));
                c+=mix(ice,blue,value)*step(.08,fract(column))*step(1.-value,g.y)*.52;
            } else c+=pulse(g,pc.graph.zw);
        }
    }
    outputColor=vec4(c,1);
}
