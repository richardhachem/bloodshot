// Atlas: two descriptors per image (data and sRGB), then packed mip planes.
// No dependence on hardware derivative availability for secondary rays.
fn wrap(j:i32,n:i32,mode:u32)->i32 {
    if(j>=0 && j<n) {return j;}
    if(mode==1u) {return clamp(j,0,n-1);}
    let period=select(n,2*n,mode==2u);
    var k=j%period;
    if(k<0){k+=period;}
    return select(k,period-1-k,k>=n);
}
fn bilinear(base:u32,size:vec2u,uv:vec2f,mode:u32)->vec3f {
    let p=uv*vec2f(size)-.5;
    let i=vec2i(floor(p));let k=fract(p);
    let x=u32(wrap(i.x,i32(size.x),mode%3u));
    let a=u32(wrap(i.x+1,i32(size.x),mode%3u));
    let y=base+size.x*u32(wrap(i.y,i32(size.y),mode/3u));
    let b=base+size.x*u32(wrap(i.y+1,i32(size.y),mode/3u));
    return mix(
        mix(texelRgb(y+x),texelRgb(y+a),k.x),
        mix(texelRgb(b+x),texelRgb(b+a),k.x),
        k.y);
}
struct UV { st:vec2f, dx:vec2f, dy:vec2f, }
fn textureMap(index:f32,color:bool,uv:UV)->vec3f {
    let id=u32(index);
    let info=texelAt(2u*((id&4095u)-1u)+u32(color));
    let mode=id>>12u;
    var size=info.xy;
    var base=info.z;
    if(info.w==1u) {return texelRgb(base);}
    // Bring very long repeating axes back into the integer sample range.
    let clamped=vec2<bool>(mode%3u==1u,mode/3u==1u);
    let st=select(uv.st,select(2.*fract(.5*uv.st),saturate(uv.st),clamped),abs(uv.st)>vec2f(16000));
    let a=uv.dx*vec2f(size);let b=uv.dy*vec2f(size);
    let ok=all(uv.st==uv.st) && all(abs(uv.st)<vec2f(3.4e38)) &&
           all(a==a) && all(b==b) && all(abs(a)<vec2f(2.e9)) && all(abs(b)<vec2f(2.e9));
    let diag=select(vec2f(0),a*a+b*b,ok);
    let xy=select(0.,a.x*a.y+b.x*b.y,ok);
    let halfD=.5*sqrt(sq(diag.x-diag.y)+4.*xy*xy);
    let mean=.5*(diag.x+diag.y);
    let major=sqrt(mean+halfD);
    // One tap of the finest level goes through the same loop below: a second
    // call site would inline the filter once more everywhere.
    let near=ok && major<=1.;
    var minor=1.;
    var lod=select(f32(info.w-1u),0.,near);
    if(!near && ok && major==major && major<1.e30) {
        minor=max(max(1.,major/16.),sqrt(max(0.,mean-halfD)));
        lod=min(log2(minor),lod);
    }
    for(var i=0u;i<u32(lod);i++) {
        base+=size.x*size.y;
        size=(size+1u)/2u;
    }
    if(!ok || (!near && all(size==vec2u(1)))) {return texelRgb(base);}
    let dir=select(vec2f(xy,mean+halfD-diag.x),vec2f(mean+halfD-diag.y,xy),diag.x>diag.y);
    // The axis is in texels of level 0, so divide by that size, as the CPU does.
    let axis=select(dir*(major/(max(1.e-15,length(dir))*vec2f(info.xy))),vec2f(0),near);
    let steps=select(u32(clamp(ceil(major/minor-.05),1.,16.)),1u,near);
    var sum=vec3f(0);
    for(var j=0u;j<steps;j++) {
        let centre=st+axis*((f32(j)+.5)/f32(steps)-.5);
        var v=bilinear(base,size,centre,mode);
        if(fract(lod)>0.) {
            v=mix(v,bilinear(base+size.x*size.y,(size+1u)/2u,centre,mode),fract(lod));
        }
        sum+=v;
    }
    return sum/f32(steps);
}
fn textureLevelR(index:f32,coord:vec2f,lodIn:f32)->f32 {
    let id=u32(index);
    let info=texelAt(2u*((id&4095u)-1u));
    let mode=id>>12u;
    var size=info.xy;
    var base=info.z;
    if(info.w<=1u) {return bitcast<vec4f>(texelAt(base)).x;}
    let clamped=vec2<bool>(mode%3u==1u,mode/3u==1u);
    let st=select(coord,select(2.*fract(.5*coord),saturate(coord),clamped),abs(coord)>vec2f(16000));
    let lod=clamp(lodIn,0.,f32(info.w-1u));
    let lvl=u32(lod);
    for(var i=0u;i<lvl;i++) {
        base+=size.x*size.y;
        size=(size+1u)/2u;
    }
    var val=bilinear(base,size,st,mode).x;
    let frac=fract(lod);
    if(frac>0. && lvl+1u<info.w) {
        val=mix(val,bilinear(base+size.x*size.y,(size+1u)/2u,st,mode).x,frac);
    }
    return val;
}
fn pomUv(index:f32,heightScale:f32,uvIn:UV,ab:vec3f,ac:vec3f,du:vec2f,dv:vec2f,
         scale:f32,f:mat3x3f,view:vec3f)->UV {
    var uv=uvIn;
    let det=du.x*dv.y-du.y*dv.x;
    if(!(abs(det)>1.e-12) || !(abs(scale)>1.e-6)) {return uv;}
    let vt=vec3f(dot(view,f[0]),dot(view,f[1]),dot(view,f[2]));
    let graze=smoothstep(.15,.45,vt.z);
    if(graze<=0.) {return uv;}
    let id=u32(index);
    let dims=vec2f(texelAt(2u*((id&4095u)-1u)).xy);
    let adx=clamp(uv.dx*dims,vec2f(-1.e6),vec2f(1.e6));
    let ady=clamp(uv.dy*dims,vec2f(-1.e6),vec2f(1.e6));
    let footPx=max(length(adx),length(ady));
    if(!(footPx<4.)) {return uv;}
    let lodFade=1.-smoothstep(2.,4.,footPx);
    let eff=heightScale*graze*lodFade;
    if(eff<=1.e-7) {return uv;}
    let invDet=1./det;
    let worldU=max(length((ab*dv.y-ac*du.y)*invDet),1.e-6);
    let worldV=max(length((ac*du.x-ab*dv.x)*invDet),1.e-6);
    let denomZ=max(vt.z,.25);
    let p=clamp(vec2f(-vt.x*(scale/worldU),vt.y*(scale/worldV))*(eff/denomZ),vec2f(-16.),vec2f(16.));
    let steps=i32(mix(20.,6.,saturate(vt.z)));
    let layerD=1./f32(steps);
    let deltaUv=p*layerD;
    let lod=max(0.,log2(max(footPx,1.e-6)));
    var curUv=uv.st;
    var prevUv=curUv;
    var curLayer=0.;
    var prevLayer=0.;
    var curDepth=1.-saturate(textureLevelR(index,curUv,lod));
    for(var i=0;i<steps && curLayer<curDepth;i++) {
        prevUv=curUv;prevLayer=curLayer;
        curUv+=deltaUv;curLayer+=layerD;
        curDepth=1.-saturate(textureLevelR(index,curUv,lod));
    }
    if(curLayer>prevLayer && curLayer>=curDepth) {
        var loL=prevLayer;var hiL=curLayer;
        var loUv=prevUv;var hiUv=curUv;
        for(var b=0;b<4;b++) {
            let midL=.5*(loL+hiL);
            let midUv=.5*(loUv+hiUv);
            let midD=1.-saturate(textureLevelR(index,midUv,lod));
            if(midL<midD) {
                loL=midL;
                loUv=midUv;
            } else {
                hiL=midL;
                hiUv=midUv;
            }
        }
        curUv=.5*(loUv+hiUv);
    }
    uv.st=curUv;
    return uv;
}
struct Surface {
    point:vec3f, axes:mat3x3f, coatAxes:mat3x3f, geometric:vec3f, base:vec3f, emission:vec3f,
    rough:f32, coatRough:f32, metal:f32, front:bool, water:f32, ao:f32, footprint:f32, level:vec3f, tissue:vec2f, strand:vec2f, err:f32,
    yarn:vec3f, // cloth: weft anisotropy (0 = warp only), weft share, weft roughness
    nap:vec4f, napRough:f32, // fuzz color, weight and roughness after their masks
    coatWiden:f32, // what specular_aa added to coatRough^4
}
fn surfOffset(s:Surface,n:vec3f)->vec3f {return offsetErr(s.point,n,s.err);}
// What specular_aa adds to alpha^2: GGX slopes have variance alpha^2/2 per axis, so averaging
// away a slope variance s2 leaves alpha^2 + 2*s2. The last term is 16-bit rounding of a unit normal.
fn normalWiden(len:f32,strength:f32,aa:f32)->f32 {
    return 2.*aa*sq(strength)*max(0.,(1.-len)/max(len,.05)-3.e-5);
}
fn widenRough(rough:f32,widen:f32)->f32 {return sqrt(sqrt(min(1.,sq(rough*rough)+widen)));}
fn tangent(n:vec3f,t:vec3f,b:vec3f)->mat3x3f {
    let v=t-n*dot(n,t);
    let x=select(unit(v),basis(n)[0],dot(v,v)<1.e-16);
    let y=cross(n,x);
    return mat3x3f(x,select(y,-y,dot(y,b)<0.),n);
}
fn footprint(coord:vec2f,u:vec2f,v:vec2f,edge:vec3f,other:vec3f,ray:vec3f,
             scale:f32,width:f32,frame:mat3x3f)->UV {
    let x=cross(other,ray);let y=cross(ray,edge);
    let d=dot(x,edge);
    let flip=vec2f(1,-1)*scale;
    let k=flip*select(0.,width/d,abs(d)>1.e-24);
    return UV(coord*flip+vec2f(0,1),k*(u*dot(x,frame[0])+v*dot(y,frame[0])),
              k*(u*dot(x,frame[1])+v*dot(y,frame[1])));
}
struct Face {
    a:u32, b:u32, c:u32, delta:u32, pose0:Pose, p:vec3f,
    edge:vec3f, other:vec3f, normal:vec3f, g:vec3f, st:vec2f, u:vec2f, v:vec2f, radial:f32,
}
fn face(h:Hit,time:f32)->Face {
    let m=objects[h.id];
    let delta=closeOffset(m.span);
    let pose0=pose(h.id,time);
    let a=indexAt(h.index);
    let b=indexAt(h.index+1u);
    let c=indexAt(h.index+2u);
    let p=position(a,delta,time);
    let edge=pose0.axis*(position(b,delta,time)-p);
    let other=pose0.axis*(position(c,delta,time)-p);
    let q=h.uv;
    let na=normal(a,delta,time);
    let nb=normal(b,delta,time);
    let nc=normal(c,delta,time);
    let shade=select(na*(1.-q.x-q.y)+nb*q.x+nc*q.y,na,all(na==nb) && all(na==nc));
    var g=unit(cross(edge,other));
    var n=unit(pose0.dual*shade);
    if(dot(n,n)<.5) {n=g;}
    let st=vertexAt(a).b.zw;
    return Face(a,b,c,delta,pose0,p,edge,other,n,g,st,vertexAt(b).b.zw-st,vertexAt(c).b.zw-st,length(shade));
}
fn faceAxes(f:Face,n:vec3f)->mat3x3f {
    let det=f.u.x*f.v.y-f.u.y*f.v.x;
    return tangent(n,(f.edge*f.v.y-f.other*f.u.y)*select(1.,-1.,det<0.),(f.other*f.u.x-f.edge*f.v.x)*det);
}
fn surface(h:Hit,r:Ray,time:f32,width:f32,frame:mat3x3f,raster:bool,allowPom:bool)->Surface {
    let m=objects[h.id];
    let surf=face(h,time);
    let a=surf.a;
    let b=surf.b;
    let c=surf.c;
    let delta=surf.delta;
    let pose0=surf.pose0;
    let p=surf.p;
    let q=h.uv;
    let edge=surf.edge;let other=surf.other;
    let st=surf.st;
    let u=surf.u;
    let v=surf.v;
    let front=dot(surf.normal,r.d)<=0.;
    let n=select(-surf.normal,surf.normal,front);
    let g=select(surf.g,-surf.g,dot(surf.g,r.d)>0.);
    let f=faceAxes(surf,n);
    let pb=position(b,delta,time);let pc=position(c,delta,time);
    let lp=(1.-q.x-q.y)*p+q.x*pb+q.y*pc;
    let span=max(abs(p),max(abs(pb),abs(pc)));
    let werr=abs(pose0.axis[0])*span.x+abs(pose0.axis[1])*span.y+abs(pose0.axis[2])*span.z;
    // Ray tracing hardware finds its own distance, whose rounding grows with the longest
    // side of the triangle and not only with the part along the normal.
    let err=select(dot(abs(g),werr),peak(werr),hasQuery)/524288.;
    var s=Surface(pose0.origin+pose0.axis*lp,f,f,g,m.base.xyz,m.emit.xyz,m.base.w,m.optic.y,m.emit.w,front,0.,1.,width,n,vec2f(1,0),vec2f(0),err,vec3f(0),vec4f(saturate(m.fuzz.xyz),m.fuzz.w),m.surface.x,0.);
    let painted=hasPaint && (m.span&BS_SPAN_PAINT)!=0u;
    var domain:Domain;
    var source:vec3f;
    var paintDelta=vec2f(0);
    if(painted) {
        let shift=(m.span&BS_SPAN_COUNT_MASK)+delta;
        let x=vertexAt(a+shift);
        let y=vertexAt(b+shift);
        let z=vertexAt(c+shift);
        let tint=x.a.xyz;
        s.base*=tint+q.x*(y.a.xyz-tint)+q.y*(z.a.xyz-tint);
        source=vec3f(x.a.w,x.b.xy);
        domain.du=vec3f(y.a.w,y.b.xy)-source;
        domain.dv=vec3f(z.a.w,z.b.xy)-source;
        source+=q.x*domain.du+q.y*domain.dv;
        let dx=vec2f(x.b.z,select(x.b.w,0.,x.b.w>=2.));
        let dy=vec2f(y.b.z,select(y.b.w,0.,y.b.w>=2.));
        let dz=vec2f(z.b.z,select(z.b.w,0.,z.b.w>=2.));
        paintDelta=dx+q.x*(dy-dx)+q.y*(dz-dx);
    }
    let leaf=hasFire && m.closeX.w==4. && m.finish.w==0.;
    let coord=select(st,vec2f(st.x,.5),leaf)+q.x*u+q.y*v;
    if(m.finish.w==-1. && m.maps.x==0.) {s.base*=coord.x;}
    var bump=vec3f(0);
    var coatBump=vec3f(0);
    // Defer Toksvig widening past roughness/coat-roughness maps (j=2,3,9) and fiber return, matching pt_surface.
    var roughVar=0.;
    var hasRoughVar=false;
    var coatRoughVar=0.;
    var hasCoatRoughVar=false;
    var kept=vec2f(1); // length of the filtered normals, for specular_aa
    var masks=vec4u(0);
    if(hasCloth) {masks=clothMasks(h.id);s.yarn.z=weftRough(h.id);}
    var solid:Planes; // the projection of Material3D.triplanar_scale
    if(hasTri && triScale(h.id)>0.) {solid=planes(s.point,n,triScale(h.id),width,true);}
    if(hasMaps) {
        var pitch=width;
        if(raster) {pitch*=min(1.,cam.mapPitch*max(0.,dot(r.d,frame[2])));}
        let baseUv=footprint(coord,u,v,edge,other,r.d,m.maps.w,pitch,frame);
        var uv=baseUv;
        let inst=m.finish.w==0.;
        let hasOther=m.maps.x!=0. || m.maps.y!=0. || m.maps.z!=0. ||
            m.pbr.x!=0. || m.pbr.y!=0. || m.pbr.z!=0. ||
            m.y.w!=0. || m.scatter.w!=0. || m.aux_maps.x!=0. || m.aux_maps.y!=0. || any(masks!=vec4u(0));
        if(hasPom && allowPom && inst && hasOther && !(hasTri && solid.on) && m.aux_maps.z>0. && m.aux_maps.w>0. && !(hasFiber && m.cone.w==6.)) {
            uv=pomUv(m.aux_maps.z,m.aux_maps.w,uv,edge,other,u,v,m.maps.w,f,-r.d);
        }
        // Thin glaze (clearcoat <= 0.3) follows substrate POM; thick lacquer stays flush.
        var coatUv=uv;
        if(m.finish.x>.3) {coatUv=baseUv;}
        // One gather site for all image roles. The registered RG16 slope
        // sheet covers only its surveyed window, not the entire albedo.
        let slope=select(0.,m.lamp.y,m.finish.w==-2.);
        let refs=array<f32,15>(m.maps.x,m.maps.y,m.maps.z,m.pbr.x,m.pbr.y,m.pbr.z,m.y.w,slope,m.scatter.w,
                               select(0.,m.aux_maps.x,inst),select(0.,m.aux_maps.y,inst),
                               f32(masks.x&65535u),f32(masks.y&65535u),f32(masks.z&65535u),f32(masks.w&65535u));
        for(var j=0u;j<select(11u,15u,hasCloth);j++) {
            if(refs[j]==0.) {continue;}
            var region=uv;
            if(j==8u || j==9u) {region=coatUv;}
            var blend=1.;
            if(j==7u) {
                let size=m.lamp.xw;
                region=UV((uv.st-m.cone.zw)/size,uv.dx/size,uv.dy/size);
                let border=min(region.st,1.-region.st);
                blend=smoothstep(0.,.03,min(border.x,border.y));
                if(blend==0.) {continue;}
            }
            var srgb=j==0u || j==4u;
            var tri=solid;
            if(hasCloth && j>=11u) {
                let mask=masks[j-11u];
                region=maskUv(mask,uv,m.maps.w);
                srgb=(mask&0x100000u)!=0u;
                tapAlpha(((mask>>16u)&3u)==3u && j<14u);
                if(hasTri) {
                    tri.on=false;
                    if((mask&0x200000u)!=0u) {
                        let l=(1.-q.x-q.y)*normal(a,delta,time)+q.x*normal(b,delta,time)+q.y*normal(c,delta,time);
                        let size=max(max(length(pose0.axis[0]),length(pose0.axis[1])),max(length(pose0.axis[2]),1.e-6));
                        tri=planes(lp,select(vec3f(0,0,1),l,dot(l,l)>1.e-20),m.maps.w,width/size,false);
                    }
                }
            }
            if(hasTri && j==6u && inst && wetMesh(h.id)) {
                tri.on=false;
                if(m.maps.w!=1.) {region=footprint(coord,u,v,edge,other,r.d,1.,pitch,frame);}
            }
            var sample=vec3f(0);
            var bend=vec3f(0);
            var bent=0.;
            for(var k=0u;k<select(1u,3u,hasTri && tri.on);k++) {
                if(hasTri && tri.on) {
                    if(tri.w[k]==0.) {continue;}
                    region=planeUv(tri,k,refs[j],srgb,j<11u);
                }
                let one=textureMap(refs[j],srgb,region);
                if(hasTri && tri.on) {
                    sample+=tri.w[k]*one;
                    let t=2.*one-1.;
                    bent+=tri.w[k]*length(t);
                    bend+=tri.w[k]*planeBend(tri,k,vec2f(t.x,t.y*select(-1.,1.,m.pbr.w>=0.))/max(.1,t.z));
                } else {sample=one;}
            }
            if(hasTri) {bend-=n*dot(n,bend);}
            if(hasCloth) {tapAlpha(false);}
            switch j {
                case 0u: {s.base*=sample;}
                case 1u: {
                    let b0=2.*sample-1.;
                    // Toksvig variance-to-roughness from mipmapped (non-renormalized) tangent normals.
                    // RG16 slope maps store Z=1 (length >= 1), so they stay untouched.
                    var nlen=length(b0);
                    if(hasTri && tri.on) {nlen=bent;}
                    if(hasCloth) {kept.x=nlen;}
                    if(m.maps.y>0. && nlen>.05 && nlen<.999) {
                        let s2=(1.-nlen)/nlen;
                        let k=min(m.detail.y,1.5);
                        roughVar=s2*k*k;
                        hasRoughVar=true;
                        if(!(m.scatter.w>0.)) {
                            coatRoughVar=roughVar;
                            hasCoatRoughVar=true;
                        }
                    }
                    bump=(f[0]*b0.x+f[1]*(b0.y*select(-1.,1.,m.pbr.w>=0.)))*(m.detail.y/max(.1,b0.z));
                    if(hasTri && tri.on) {bump=bend*m.detail.y;}
                }
                case 2u: {s.rough*=sample.x;s.yarn.z*=sample.x;s.tissue=sample.yz;}
                case 3u: {s.rough*=sample.y;s.yarn.z*=sample.y;s.metal*=sample.z;}
                case 4u: {s.emission*=sample;}
                case 5u: {s.metal*=sample.x;}
                case 6u: {s.water=m.x.w*sample.x;}
                case 7u: {
                    let t=2.*sample-1.;
                    bump=mix(bump,f[0]*t.x+f[1]*t.y,blend);
                }
                case 8u: {
                    let coatStr=select(1.,m.surface.w,inst);
                    let c0=2.*sample-1.;
                    var cnlen=length(c0);
                    if(hasTri && tri.on) {cnlen=bent;}
                    if(hasCloth) {kept.y=cnlen;}
                    if(m.scatter.w>0. && cnlen>.05 && cnlen<.999) {
                        let cs2=(1.-cnlen)/cnlen;
                        let ck=min(coatStr,1.5);
                        coatRoughVar=cs2*ck*ck;
                        hasCoatRoughVar=true;
                    }
                    coatBump=(f[0]*c0.x+f[1]*(c0.y*select(-1.,1.,m.pbr.w>=0.)))*(coatStr/max(.1,c0.z));
                    if(hasTri && tri.on) {coatBump=bend*coatStr;}
                }
                case 9u: {s.coatRough=saturate(s.coatRough*sample.x);}
                case 10u: {s.ao=mix(1.,saturate(sample.x),saturate(m.spec_tint.w));}
                default: {if(hasCloth) {clothMask(&s,h.id,j-11u,sample);}}
            }
        }
    }
    if(painted && (paintDelta.x!=0. || paintDelta.y!=0.)) {
        s.rough=saturate(s.rough+paintDelta.x);
        s.yarn.z=saturate(s.yarn.z+paintDelta.x);
        s.metal=saturate(s.metal+paintDelta.y);
    }
    if(hasFiber && m.finish.w==0. && m.cone.w==6.) {return strand(s,surf,-r.d,time);}
    let baseCoatRough=s.coatRough;
    if(hasCloth && hasMaps) {
        let aa=clothAa(h.id);
        if(aa>0.) {
            hasRoughVar=false;hasCoatRoughVar=false;
            if(hasTri && solid.on) {kept/=solid.w.x+solid.w.y+solid.w.z;}
            let widen=normalWiden(kept.x,m.detail.y,aa);
            s.rough=widenRough(s.rough,widen);
            s.yarn.z=widenRough(s.yarn.z,widen);
            if(m.scatter.w>0.) {
                s.coatRough=widenRough(s.coatRough,normalWiden(kept.y,select(1.,m.surface.w,m.finish.w==0.),aa));
            } else {
                s.coatRough=widenRough(s.coatRough,widen);
                s.coatWiden=sq(sq(s.coatRough))-sq(sq(baseCoatRough));
            }
        }
    }
    if(hasMaps && hasRoughVar) {
        s.rough=sqrt(saturate(s.rough*s.rough+roughVar));
        s.yarn.z=sqrt(saturate(s.yarn.z*s.yarn.z+roughVar));
    }
    if(hasMaps && hasCoatRoughVar) {
        s.coatRough=sqrt(saturate(s.coatRough*s.coatRough+coatRoughVar));
    }
    let smoothYarn=s.rough;
    if(hasFire && m.closeX.w>=2.) {
        let spent=mix(st.y,vertexAt(a+delta).b.w,time);
        charSurface(&s,leaf,spent);
    }
    var aged=!(hasWeather && weathered(h.id));
    if(hasDetail) {
        if(m.finish.y>0. || m.detail.w>0.) {
            var pitch=width;
            if(painted) {
                pitch=domainWidth(&domain,edge,other,r.d,width,frame);
            } else {
                source=p+q.x*(position(b,delta,time)-p)+q.y*(position(c,delta,time)-p);
            }
            if(m.closeOffset.w==2. && (m.cone.w==3. || m.cone.w==7.)) {
                source=rollGrain(m,source,pose0.axis,time);
            }
            if(m.finish.w==0. && m.cone.w==7.) {
                agate(&s,source*m.detail.x,pitch*m.detail.x,m.finish.y);
            } else if(m.finish.w==0. && m.cone.w==8.) {
                if(m.detail.x>0.) {
                    let loops=footprint(coord,u,v,edge,other,r.d,m.detail.x,width,frame);
                    bump+=knit(&s,source*m.detail.x,coord*m.detail.x,loops,m.finish.y);
                }
            } else if(m.finish.w==0. && m.cone.w>=9. && m.cone.w<=12.) {
                if(m.detail.x>0.) {
                    let wm=footprint(coord,u,v,edge,other,r.d,m.detail.x,width,frame);
                    bump+=weave(&s,i32(m.cone.w+.5),coord,m.detail.x,wm,m.finish.y);
                }
            } else {bump+=grain(m,source,pitch,&s,domain);}
        }
        if(m.z.w>0. || m.x.w>0.) {
            if(m.z.w>0. || m.y.w==0.) {
                let t=relief(s.point*2.6)+.31*relief(s.point*11.7);
                if(m.z.w>0.) {
                    let stain=saturate(.45+t.w)*m.z.w;
                    s.base*=mix(vec3f(1),vec3f(.79,.66,.41),stain);
                    s.rough=mix(s.rough,.87,stain);
                    bump+=stain*(t.x*f[0]+t.y*f[1])*.24;
                }
                if(hasWeather && !aged) {weather(&s,&bump,h.id,s.point,n,width);aged=true;}
                if(m.y.w==0.) {s.water=m.x.w*(1.-smoothstep(-.15,.28,t.w));}
            }
            let film=saturate(s.water);
            if(film>0.) {
                s.base*=1.-.60*film;
                s.rough=mix(s.rough,.39,film);
            }
            if(s.water>.45) {
                let pool=smoothstep(.45,.95,s.water);
                bump*=1.-pool;
                if(!(m.scatter.w>0.)) {s.coatRough=mix(s.coatRough,baseCoatRough,pool);}
                if(hasCloth) {s.coatWiden=min(s.coatWiden,max(0.,sq(sq(s.coatRough))-sq(sq(baseCoatRough))));}
            }
        }
    }
    if(hasWeather && !aged) {weather(&s,&bump,h.id,s.point,n,width);}
    if((hasMaps || hasDetail || hasWeather) && dot(bump,bump)>0.) {
        let tilted=unit(n+bump);
        if(dot(tilted,r.d)<-1.e-5) {s.axes=tangent(tilted,f[0],f[1]);}
    }
    if(hasMaps && m.scatter.w>0.) {
        let view=-r.d;
        let cs=dot(coatBump,view);
        if(cs<0.) {coatBump*=min(1.,.8*dot(n,view)/(-cs));}
        s.coatAxes=tangent(unit(n+coatBump),f[0],f[1]);
    } else {s.coatAxes=s.axes;}
    if(hasCloth) {s.yarn.z=saturate(s.yarn.z+s.rough-smoothYarn);}
    s.base=saturate(s.base);
    return s;
}

// What surface() would report as the emission of a textured studio panel.
fn panelGlow(h:Hit,r:Ray,time:f32,width:f32)->vec3f {
    let m=objects[h.id];
    let f=face(h,time);
    let uv=footprint(f.st+h.uv.x*f.u+h.uv.y*f.v,f.u,f.v,f.edge,f.other,r.d,m.maps.w,width,basis(r.d));
    return m.emit.xyz*textureMap(m.pbr.y,true,uv);
}
// Project a Burley diffusion sample onto the same connected sheet.
// Use geometric normals for path lengths and the local map for light.
struct SkinPoint { point:vec3f, n:vec3f, facet:vec3f, valid:bool, }
fn metalMapped(m:Object)->bool {return hasMaps && m.emit.w>0. && (m.pbr.x>0. || m.pbr.z>0.);}
fn skinHit(id:u32,start:vec3f,axis:vec3f,reach:f32,time:f32,width:f32,side:f32,metalU:f32)->SkinPoint {
    var at:SkinPoint;
    let h=intersect(Ray(start,-axis),time,nearestShadow,reach);
    if(h.id!=id) {return at;}
    let m=objects[id];let f=face(h,time);
    var n=f.normal;
    if(dot(n,axis)*side<.66 || abs(dot(f.g,axis))<.66) {return at;}
    let g=select(-f.g,f.g,dot(n,f.g)>0.);
    let metals=metalMapped(m);
    if(hasMaps && (metals || any(m.maps.yz>vec2f(0)))) {
        let st=f.st+h.uv.x*f.u+h.uv.y*f.v;
        let uv=footprint(st,f.u,f.v,f.edge,f.other,-axis,m.maps.w,width,basis(-axis));
        // An exit counts by the part of the surface there that is not metal.
        let maps=vec4f(m.maps.z,select(vec2f(0),m.pbr.xz,metals),m.maps.y);
        var metal=m.emit.w;
        for(var j=0u;j<4u;j++) {
            if(!(maps[j]>0.)) {continue;}
            let texel=textureMap(maps[j],false,uv);
            if(j==0u) {
                if(texel.y<.5) {return at;}
                continue;
            }
            if(j<3u) {
                metal*=select(texel.x,texel.z,j==1u);
                continue;
            }
            let b=faceAxes(f,n);
            let q=2.*texel-1.;
            var slope=(b[0]*q.x+b[1]*(q.y*select(-1.,1.,m.pbr.w>=0.)))*(m.detail.y/max(.1,q.z));
            let z=dot(slope,g);
            if(z<0.) {slope*=min(1.,-.8*dot(n,g)/z);}
            n=unit(n+slope);
        }
        if(metals && (metal>=1. || (metal>0. && metalU<metal))) {return at;}
    }
    return SkinPoint(start-axis*h.t,n,g,true);
}
struct Diffusion { at:SkinPoint, gain:vec3f, }
fn rwFinite1(x:f32)->bool {return (bitcast<u32>(x)&0x7fffffffu)<0x7f800000u;}
fn rwFinite3(v:vec3f)->bool {return all((bitcast<vec3u>(v)&vec3u(0x7fffffffu))<vec3u(0x7f800000u));}
fn rwRand(state:ptr<function,u32>)->f32 {*state+=0x9e3779b9u;return random01(*state);}
fn rwExpNeg(t:vec3f)->vec3f {return select(exp(-min(t,vec3f(80.))),vec3f(0),t>vec3f(80.));}
fn rwHgDir(d:vec3f,g:f32,u0:f32,u1:f32)->vec3f {
    var mu=2.*u0-1.;
    if(abs(g)>=1.e-4) {mu=(1.+g*g-sq((1.-g*g)/(1.-g+2.*g*u0)))/(2.*g);}
    mu=clamp(mu,-1.,1.);
    let xy=disk(u1,max(0.,1.-mu*mu));
    let b=basis(d);
    return unit(b[0]*xy.x+b[1]*xy.y+d*mu);
}
fn rwSameInstanceHit(id:u32,origin:vec3f,dir:vec3f,tMax:f32,time:f32)->Hit {
    let r=Ray(origin,dir);
    var tMin=0.;
    for(var skip=0u;skip<16u;skip++) {
        let h=traverse(r,time,nearestShadow,tMin,tMax);
        if(h.id==none) {break;}
        if(h.id==id && h.t>1.e-7) {return h;}
        let adv=select(1.e-6,bitcast<f32>(bitcast<u32>(h.t)+1u),h.t>0.);
        tMin=max(tMin,adv);
        if(tMin>tMax) {break;}
    }
    return Hit(tMax,vec2f(0),none,none);
}
// Volumetric 3D Random-Walk SSS (mirrors src/linux/trace/subsurface_walk.h).
// Returns perceived throughput including mapped albedo in gain.
fn tissueRandomWalk(id:u32,s:Surface,d:vec3f,g:f32,time:f32,width:f32,u:vec3f)->Diffusion {
    let m=objects[id];
    let axis=s.geometric;
    let at=SkinPoint(s.point,select(s.level,s.axes[2],m.maps.y>0.),axis,true);
    let A=saturate(s.base);
    if(peak(A)<=0. || !rwFinite3(A)) {return Diffusion(at,vec3f(0));}
    let sv=vec3f(4.09712)+4.20863*A-sqrt(max(vec3f(0),vec3f(9.59217)+41.6808*A+17.7126*A*A));
    let s2=saturate(sv*sv);
    let alpha=min(vec3f(.999999),max(vec3f(0),(vec3f(1)-s2)/max(vec3f(1.e-6),vec3f(1)-g*s2)));
    let sigmaT=max(vec3f(1)/max(d,vec3f(1.e-5)),vec3f(1.e-6));
    let sigmaS=alpha*sigmaT;
    if(!rwFinite3(sigmaT) || !rwFinite3(sigmaS)) {return Diffusion(at,vec3f(0));}
    var rng=hash32(bitcast<u32>(u.x)^0xc2b2ae35u)
          ^ hash32(bitcast<u32>(u.y)^0x9e3779b9u)
          ^ hash32(bitcast<u32>(u.z)^0x85ebca6bu);
    let inN=-axis;
    var pos=surfOffset(s,inN);
    let eb=basis(inN);
    let ur=rwRand(&rng)*.9999;
    let uphi=rwRand(&rng);
    let dxy=disk(uphi,ur);
    var dir=unit(eb[0]*dxy.x+eb[1]*dxy.y+inN*sqrt(max(1.e-6,1.-ur)));
    var throughput=vec3f(1);
    for(var step=0u;step<32u;step++) {
        let wsum=throughput.x+throughput.y+throughput.z;
        if(!(wsum>1.e-20) || !rwFinite3(throughput)) {break;}
        let pmf=throughput/wsum;
        let uc=rwRand(&rng);
        var ch=select(select(2u,1u,uc<pmf.x+pmf.y),0u,uc<pmf.x);
        if(pmf[ch]<=0.) {
            ch=select(select(2u,1u,pmf.y>=pmf.z),select(2u,0u,pmf.x>=pmf.z),pmf.x>=pmf.y);
        }
        let t=-log(max(1.e-7,1.-rwRand(&rng)))/sigmaT[ch];
        if(!rwFinite1(t) || !(t>0.)) {break;}
        let h=rwSameInstanceHit(id,pos,dir,t,time);
        if(h.id!=none) {
            let tr=rwExpNeg(sigmaT*h.t);
            let pdf=dot(pmf,tr);
            if(!(pdf>1.e-30)) {break;}
            throughput*=tr/pdf;
            if(!rwFinite3(throughput)) {break;}
            let gain=clamp(throughput,vec3f(0),vec3f(64.));
            let pExit=pos+dir*h.t;
            let f=face(h,time);
            let facet=select(-f.g,f.g,dot(f.g,dir)>=0.);
            var n=select(-f.normal,f.normal,dot(f.normal,facet)>=0.);
            if(hasMaps && m.maps.y>0.) {
                let st=f.st+h.uv.x*f.u+h.uv.y*f.v;
                let uv=footprint(st,f.u,f.v,f.edge,f.other,dir,m.maps.w,width,basis(dir));
                let tb=faceAxes(f,n);
                let q=2.*textureMap(m.maps.y,false,uv)-1.;
                var slope=(tb[0]*q.x+tb[1]*(q.y*select(-1.,1.,m.pbr.w>=0.)))*(m.detail.y/max(.1,q.z));
                let z=dot(slope,facet);
                if(z<0.) {slope*=min(1.,-.8*dot(n,facet)/z);}
                n=unit(n+slope);
            }
            return Diffusion(SkinPoint(pExit,n,facet,true),gain);
        }
        pos+=dir*t;
        let tr=rwExpNeg(sigmaT*t);
        let pdf=dot(pmf,sigmaT*tr);
        if(!(pdf>1.e-30)) {break;}
        throughput*=(sigmaS*tr)/pdf;
        if(!rwFinite3(throughput)) {break;}
        if(step>=4u) {
            let q=clamp(peak(throughput),.05,.95);
            if(rwRand(&rng)>=q) {break;}
            throughput/=q;
        }
        let u0=rwRand(&rng);
        let u1=rwRand(&rng);
        dir=rwHgDir(dir,g,u0,u1);
    }
    return Diffusion(at,vec3f(0));
}
fn diffusePatch(id:u32,s:Surface,time:f32,width:f32,u:f32,salt:u32)->Diffusion {
    let m=objects[id];let mm=m.closeZ.w;
    let d=select(max(mm*vec3f(2.353,.879,.666)/(3.5+100.*pow(abs(s.base-.33),vec3f(4))),vec3f(1.e-20)),
                 max(select(1.,mm,mm>0.)*m.media.xyz,vec3f(1.e-5)),
                 any(m.media.xyz>vec3f(0)));
    if(m.lamp.z<=-1.) {
        let g=clamp(-m.lamp.z-2.,-.9,.9);
        let u3=vec3f(u,random01(salt^0xa14159e3u),random01(salt^0x4da7bdbbu));
        return tissueRandomWalk(id,s,d,g,time,width,u3);
    }
    let k=.82;let a=3.*peak(d);
    let tail=(1.-u)*(1.+k*u);let r=-a*log(tail);
    let dr=a*(1.-k+2.*k*u)/tail;
    let xy=r*disk(random01(salt^0xa14159e3u),1.);
    let p=s.point;
    let axis=s.geometric;
    let reach=.44*r;
    var at=SkinPoint(p,select(s.level,s.axes[2],m.maps.y>0.),axis,true);
    var dist=r;var jac=1.;
    var gain=vec3f(0);
    // First the exit point near p, then the far side of a thin part. One call site: each inlines
    // a ray query and the texture filters.
    var probe=Ray(p+basis(axis)*vec3f(xy,reach),axis);
    var span=2.*reach;
    var side=1.;
    var wanted=reach>length(offset(p,axis)-p);
    for(var j=0u;j<2u;j++) {
        var out:SkinPoint;
        if(wanted) {
            var metalU=1.;
            if(metalMapped(m)) {metalU=random01(salt^select(0x27d4eb2fu,0x517cc1b7u,j==0u));}
            out=skinHit(id,probe.o,probe.d,span,time,width,side,metalU);
        }
        if(j==0u) {
            if(out.valid) {
                at=out;
                dist=max(r,length(at.point-p));
                jac=r/(dist*abs(dot(axis,at.facet)));
            }
            let e=exp(-dist/(3.*d));
            gain=.25*(e+e*e*e)/d*(jac*dr);
            wanted=s.tissue.y>.15;
            probe=Ray(offset(at.point,-at.facet),at.facet);
            span=12.*max(mm,peak(d));
            side=-1.;
        } else if(out.valid) {
            let share=.5*s.tissue.y*exp(-length(at.point-out.point)/(3.*d));
            let chance=peak(share);
            if(random01(salt^0x4da7bdbbu)<chance) {
                gain*=share/chance;
                at=out;
            } else {gain*=(1.-share)/(1.-chance);}
        }
    }
    return Diffusion(at,gain);
}
