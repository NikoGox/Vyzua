"""Genera un modelo de prueba por formato (la misma escena: cubo, esfera y cono con colores) y varios archivos danados."""
import base64, json, math, os, struct, sys, zipfile, zlib
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
P = lambda n: os.path.join(out, n)

def cube(c, s):
    v = [(c[0]+s*x, c[1]+s*y, c[2]+s*z) for x in (-1,1) for y in (-1,1) for z in (-1,1)]
    return v, [(0,1,3,2),(4,6,7,5),(0,4,5,1),(2,3,7,6),(0,2,6,4),(1,5,7,3)]
def sphere(c, r, n=24, m=16):
    v = [(c[0]+r*math.sin(math.pi*i/m)*math.cos(2*math.pi*j/n), c[1]+r*math.cos(math.pi*i/m), c[2]+r*math.sin(math.pi*i/m)*math.sin(2*math.pi*j/n)) for i in range(m+1) for j in range(n)]
    return v, [(i*n+j, i*n+(j+1)%n, (i+1)*n+(j+1)%n, (i+1)*n+j) for i in range(m) for j in range(n)]
def cone(c, r, h, n=32):
    v = [(c[0]+r*math.cos(2*math.pi*j/n), c[1], c[2]+r*math.sin(2*math.pi*j/n)) for j in range(n)] + [(c[0], c[1]+h, c[2])]
    return v, [(j, n, (j+1)%n) for j in range(n)] + [tuple(range(n))]
parts = [("Cubo", *cube((-2.4,1,0),1), (0.9,0.25,0.2)), ("Esfera", *sphere((0,1.2,0),1.2), (0.2,0.7,0.35)), ("Cono", *cone((2.6,0,0),1.1,2.6), (0.2,0.4,0.95))]
tri = lambda f: [(p[0], p[i], p[i+1]) for p in f for i in range(1, len(p)-1)]
zup = lambda v: (v[0], -v[2], v[1])

# OBJ + MTL con textura TGA RLE
with open(P("escena.mtl"),"w") as f:
    for n,_,_,c in parts: f.write(f"newmtl m{n}\nKd {c[0]} {c[1]} {c[2]}\n" + ("map_Kd damero.tga\n" if n=="Cubo" else ""))
rle = b"".join(bytes([128|7]) + (bytes((40,40,230)) if (x+y)%2 else bytes((240,240,240))) for y in range(8) for _ in range(8) for x in range(8))
open(P("damero.tga"),"wb").write(struct.pack("<BBBHHBHHHHBB",0,0,10,0,0,0,0,0,64,64,24,0)+rle)
with open(P("obj_materiales.obj"),"w") as f:
    f.write("mtllib escena.mtl\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"); b=1
    for n,v,fs,_ in parts:
        f.write(f"o {n}\nusemtl m{n}\n"+"".join("v %f %f %f\n"%p for p in v))
        f.write("".join("f "+" ".join(f"{i+b}/{k%4+1}" for k,i in enumerate(p))+"\n" for p in fs)); b+=len(v)
with open(P("obj_simple.obj"),"w") as f:
    b=1
    for n,v,fs,_ in parts:
        f.write(f"g {n}\n"+"".join("v %f %f %f\n"%p for p in v)+"".join("f "+" ".join(str(i-len(v)) for i in p)+"\n" for p in fs))
# poligono concavo
star=[(math.cos(math.pi*i/5+math.pi/2)*(1 if i%2==0 else .4), math.sin(math.pi*i/5+math.pi/2)*(1 if i%2==0 else .4), 0) for i in range(10)]
open(P("obj_estrella.obj"),"w").write("".join("v %f %f %f\n"%p for p in star)+"f "+" ".join(str(i+1) for i in range(10))+"\n")
# STL
facets=[[zup(v[i]) for i in t] for _,v,fs,_ in parts for t in tri(fs)]
open(P("stl_binario.stl"),"wb").write(b"solid trampa".ljust(80,b"\0")+struct.pack("<I",len(facets))+b"".join(struct.pack("<12fH",0,0,0,*[c for p in t for c in p],0) for t in facets))
with open(P("stl_texto.stl"),"w") as f:
    for n,v,fs,_ in parts:
        f.write(f"solid {n}\n"+"".join("facet normal 0 0 0\nouter loop\n"+"".join("vertex %g %g %g\n"%zup(v[i]) for i in t)+"endloop\nendfacet\n" for t in tri(fs))+f"endsolid {n}\n")
# PLY y OFF
V=[(p,c) for _,v,_,c in parts for p in v]; F=[]; b=0
for _,v,fs,_ in parts: F+=[[i+b for i in p] for p in fs]; b+=len(v)
hd=lambda fmt,nf:(f"ply\nformat {fmt} 1.0\nelement vertex {len(V)}\n"+"".join(f"property float {a}\n" for a in "xyz")+"".join(f"property uchar {a}\n" for a in("red","green","blue"))+(f"element face {nf}\nproperty list uchar int vertex_indices\n" if nf else "")+"end_header\n").encode()
rgb=lambda c:[int(x*255) for x in c]
open(P("ply_texto.ply"),"wb").write(hd("ascii",len(F))+"".join("%f %f %f %d %d %d\n"%(*p,*rgb(c)) for p,c in V).encode()+"".join(f"{len(p)} {' '.join(map(str,p))}\n" for p in F).encode())
for e,n in (("<","little"),(">","big")):
    open(P(f"ply_{n}.ply"),"wb").write(hd(f"binary_{n}_endian",len(F))+b"".join(struct.pack(e+"3f3B",*p,*rgb(c)) for p,c in V)+b"".join(struct.pack(e+f"B{len(p)}i",len(p),*p) for p in F))
open(P("ply_nube.ply"),"wb").write(hd("ascii",0)+"".join("%f %f %f %d %d %d\n"%(*p,*rgb(c)) for p,c in V).encode())
open(P("off_escena.off"),"w").write(f"OFF\n# comentario\n{len(V)} {len(F)} 0\n"+"".join("%f %f %f\n"%p for p,_ in V)+"".join(f"{len(p)} {' '.join(map(str,p))}\n" for p in F))
# glTF / GLB: jerarquia con rotacion, indices ushort, color lineal
bin_=b""; views=[]; acc=[]; meshes=[]; nodes=[]
for k,(n,v,fs,c) in enumerate(parts):
    t=[i for q in tri(fs) for i in q]
    for data,ct,ty,cnt in ((b"".join(struct.pack("<3f",*p) for p in v),5126,"VEC3",len(v)),(struct.pack(f"<{len(t)}H",*t),5123,"SCALAR",len(t))):
        views.append({"buffer":0,"byteOffset":len(bin_),"byteLength":len(data)}); acc.append({"bufferView":len(views)-1,"componentType":ct,"type":ty,"count":cnt}); bin_+=data+b"\0"*(-len(data)%4)
    meshes.append({"name":n,"primitives":[{"attributes":{"POSITION":k*2},"indices":k*2+1,"material":k}]}); nodes.append({"mesh":k,"name":n})
nodes.append({"children":[0,1,2],"rotation":[0,math.sin(.3),0,math.cos(.3)],"scale":[2,2,2]})
g={"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[3]}],"nodes":nodes,"meshes":meshes,"accessors":acc,"bufferViews":views,"buffers":[{"byteLength":len(bin_)}],"materials":[{"name":"m"+n,"pbrMetallicRoughness":{"baseColorFactor":[*[x**2.2 for x in c],1]}} for n,_,_,c in parts]}
js=json.dumps(g).encode(); js+=b" "*(-len(js)%4)
glb=struct.pack("<4sII",b"glTF",2,28+len(js)+len(bin_))+struct.pack("<I4s",len(js),b"JSON")+js+struct.pack("<I4s",len(bin_),b"BIN\0")+bin_
open(P("glb_escena.glb"),"wb").write(glb)
open(P("datos escena.bin"),"wb").write(bin_); g["buffers"][0]["uri"]="datos%20escena.bin"; json.dump(g,open(P("gltf_externo.gltf"),"w"))
g["buffers"][0]["uri"]="data:application/octet-stream;base64,"+base64.b64encode(bin_).decode(); json.dump(g,open(P("gltf_incrustado.gltf"),"w"))
# 3MF con componentes y archivo secundario (como Bambu/Prusa)
hexc=lambda c:"#%02X%02X%02X"%tuple(rgb(c)); ns='xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02" xmlns:p="http://schemas.microsoft.com/3dmanufacturing/production/2015/06"'
objs="".join(f'<object id="{k+1}" name="{n}" type="model" pid="9" pindex="{k}"><mesh><vertices>'+"".join('<vertex x="%f" y="%f" z="%f"/>'%zup(p) for p in v)+"</vertices><triangles>"+"".join('<triangle v1="%d" v2="%d" v3="%d"/>'%t for t in tri(fs))+"</triangles></mesh></object>" for k,(n,v,fs,_) in enumerate(parts))
with zipfile.ZipFile(P("3mf_componentes.3mf"),"w",zipfile.ZIP_DEFLATED) as z:
    z.writestr("_rels/.rels",'<?xml version="1.0"?><Relationships><Relationship Target="/3D/3dmodel.model" Id="r" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
    z.writestr("3D/Objects/piezas.model",f'<?xml version="1.0"?><model {ns}><resources><basematerials id="9">'+"".join(f'<base name="{n}" displaycolor="{hexc(c)}"/>' for n,_,_,c in parts)+f"</basematerials>{objs}</resources><build/></model>")
    z.writestr("3D/3dmodel.model",f'<?xml version="1.0"?><model {ns}><resources><object id="20"><components>'+"".join(f'<component p:path="/3D/Objects/piezas.model" objectid="{k+1}" transform="1 0 0 0 1 0 0 0 1 0 0 0"/>' for k in range(3))+'</components></object></resources><build><item objectid="20" transform="1 0 0 0 1 0 0 0 1 100 50 0"/></build></model>')
# DAE
def daegeo(n,v,fs): return f'<geometry id="g{n}" name="{n}"><mesh><source id="p{n}"><float_array id="a{n}" count="{len(v)*3}">'+" ".join("%f %f %f"%zup(p) for p in v)+f'</float_array><technique_common><accessor source="#a{n}" count="{len(v)}" stride="3"/></technique_common></source><vertices id="v{n}"><input semantic="POSITION" source="#p{n}"/></vertices><polylist material="s" count="{len(fs)}"><input semantic="VERTEX" source="#v{n}" offset="0"/><vcount>'+" ".join(str(len(p)) for p in fs)+"</vcount><p>"+" ".join(str(i) for p in fs for i in p)+"</p></polylist></mesh></geometry>"
open(P("dae_escena.dae"),"w").write('<?xml version="1.0"?><COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1"><asset><up_axis>Z_UP</up_axis></asset><library_effects>'+"".join(f'<effect id="e{n}"><profile_COMMON><technique sid="c"><lambert><diffuse><color>{c[0]} {c[1]} {c[2]} 1</color></diffuse></lambert></technique></profile_COMMON></effect>' for n,_,_,c in parts)+"</library_effects><library_materials>"+"".join(f'<material id="m{n}" name="m{n}"><instance_effect url="#e{n}"/></material>' for n,*_ in parts)+"</library_materials><library_geometries>"+"".join(daegeo(n,v,f) for n,v,f,_ in parts)+'</library_geometries><library_visual_scenes><visual_scene id="S">'+"".join(f'<node name="{n}"><rotate>0 0 1 30</rotate><instance_geometry url="#g{n}"><bind_material><technique_common><instance_material symbol="s" target="#m{n}"/></technique_common></bind_material></instance_geometry></node>' for n,*_ in parts)+'</visual_scene></library_visual_scenes><scene><instance_visual_scene url="#S"/></scene></COLLADA>')
# FBX ASCII y binario (7400 y 7500) desde el mismo arbol
def tree():
    O=[]; C=[]
    for k,(n,v,fs,c) in enumerate(parts):
        a,b,m=1000+k,2000+k,3000+k
        O.append(("Geometry",[a,f"Geometry::{n}","Mesh"],[("Vertices",[("d",[x for p in v for x in p])],[]),("PolygonVertexIndex",[("i",[i if j<len(p)-1 else -i-1 for p in fs for j,i in enumerate(p)])],[]),("LayerElementMaterial",[0],[("MappingInformationType",["AllSame"],[]),("ReferenceInformationType",["IndexToDirect"],[]),("Materials",[("i",[0])],[])])]))
        O.append(("Model",[b,f"Model::{n}","Mesh"],[("Properties70",[],[("P",["Lcl Rotation","Lcl Rotation","","A",0.0,25.0,0.0],[]),("P",["Lcl Scaling","Lcl Scaling","","A",1.0,1.0,1.0],[])])]))
        O.append(("Material",[m,f"Material::m{n}",""],[("Properties70",[],[("P",["DiffuseColor","Color","","A",*[x**2.2 for x in c]],[])])]))
        C+=[("C",["OO",a,b],[]),("C",["OO",b,0],[]),("C",["OO",m,b],[])]
    return [("GlobalSettings",[],[("Properties70",[],[("P",["UpAxis","int","Integer","",1],[])])]),("Objects",[],O),("Connections",[],C)]
def asc(n,d=0):
    name,props,kids=n; t="\t"*d; s=[]
    for p in props:
        if isinstance(p,tuple): return f"{t}{name}: *{len(p[1])} {{\n{t}\ta: {','.join(repr(x) for x in p[1])}\n{t}}} \n"
        s.append(f'"{p}"' if isinstance(p,str) else repr(p))
    return f"{t}{name}: {', '.join(s)}"+(" {\n"+"".join(asc(k,d+1) for k in kids)+f"{t}}}\n" if kids else "\n")
open(P("fbx_texto.fbx"),"w").write("; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n\tFBXVersion: 7400\n}\n"+"".join(asc(n) for n in tree()))
def binr(n,at,w):
    name,props,kids=n; ps=b""
    for p in props:
        if isinstance(p,tuple):
            raw=struct.pack(f"<{len(p[1])}{p[0]}",*p[1]); z=zlib.compress(raw); ps+=p[0].encode()+struct.pack("<III",len(p[1]),1,len(z))+z
        elif isinstance(p,str):
            q=p.split("::"); q=(q[1]+"\0\x01"+q[0] if len(q)==2 else p).encode(); ps+=b"S"+struct.pack("<I",len(q))+q
        elif isinstance(p,float): ps+=b"D"+struct.pack("<d",p)
        else: ps+=b"L"+struct.pack("<q",p)
    h=(24 if w else 12)+1+len(name); body=ps
    for k in kids: body+=binr(k,at+h+len(body),w)
    if kids: body+=b"\0"*(25 if w else 13)
    return struct.pack("<QQQB" if w else "<IIIB",at+h+len(body),len(props),len(ps),len(name))+name.encode()+body
for ver in (7400,7500):
    d=b"Kaydara FBX Binary  \0\x1a\0"+struct.pack("<I",ver)
    for n in tree(): d+=binr(n,len(d),ver>=7500)
    open(P(f"fbx_binario_{ver}.fbx"),"wb").write(d+b"\0"*(25 if ver>=7500 else 13))
# Archivos danados: cada formato truncado y con bytes alterados
bad=os.path.join(out,"danados"); os.makedirs(bad,exist_ok=True); import random; R=random.Random(7)
for f in sorted(os.listdir(out)):
    q=P(f)
    if not os.path.isfile(q) or f.endswith((".mtl",".tga",".bin")): continue
    d=open(q,"rb").read(); n,e=os.path.splitext(f)
    for i in range(6):
        x=bytearray(d[:R.randrange(1,len(d))] if i<2 else d)
        if i>=2:
            for _ in range(R.choice((1,8,60))): x[R.randrange(len(x))]=R.randrange(256)
        open(os.path.join(bad,f"{n}_{i}{e}"),"wb").write(x)
open(os.path.join(bad,"compilador.obj"),"wb").write(b"\x64\x86\x05\0"+b"\0"*500)
open(os.path.join(bad,"vacio.stl"),"wb").close()
