"""Indexed batch geometry for the workshop. Coordinates in metres, glTF +Y up."""
from collections import defaultdict
from math import cos, sin, tau, sqrt
import hashlib
import json
import struct
import numpy as np


def sub(a,b):
    return tuple(i-j for i,j in zip(a,b))


def add(a,b):
    return tuple(i+j for i,j in zip(a,b))


def mul(a,s):
    return tuple(i*s for i in a)


def cross(a,b):
    x,y,z = a
    u,v,w = b
    return y*w-z*v,z*u-x*w,x*v-y*u


def length(a):
    return sqrt(sum(i*i for i in a))


def unit(a):
    return mul(a,1/max(1e-12,length(a)))


def axes(direction):
    z = unit(direction)
    x = unit(cross((0,1,0) if abs(z[1])<.95 else (0,0,1),z))
    return x,cross(z,x),z


def rotation(rot):
    a,b,c = rot
    x,y,z = cos(a),cos(b),cos(c)
    u,v,w = sin(a),sin(b),sin(c)
    return ((y*z,y*w,-v),(u*v*z-x*w,u*v*w+x*z,u*y),(x*v*z+u*w,x*v*w-u*z,x*y))


def world(p,basis,q):
    return tuple(p[i]+q[0]*basis[0][i]+q[1]*basis[1][i]+q[2]*basis[2][i] for i in range(3))


def tangents(vertices,triangles):
    """Accumulate tangent frames across smooth rings, respecting UV seams."""
    p = vertices[triangles]
    d,e = p[:,1]-p[:,0],p[:,2]-p[:,0]
    det = d[:,6]*e[:,7]-d[:,7]*e[:,6]
    scale = np.divide(1,det,out=np.zeros_like(det),where=abs(det)>1e-10)[:,None]
    s = (d[:,:3]*e[:,7:8]-e[:,:3]*d[:,7:8])*scale
    t = (e[:,:3]*d[:,6:7]-d[:,:3]*e[:,6:7])*scale
    n = vertices[:,3:6]
    u,v = np.zeros_like(n),np.zeros_like(n)
    for idx in triangles.T:
        np.add.at(u,idx,s)
        np.add.at(v,idx,t)
    u -= n*(n*u).sum(axis=1,keepdims=True)
    zero = np.linalg.norm(u,axis=1)<.000001
    u[zero] = np.cross(n[zero],np.eye(3)[np.argmin(abs(n[zero]),axis=1)])
    u /= np.linalg.norm(u,axis=1,keepdims=True)
    sign = np.where((np.cross(n,u)*v).sum(axis=1)<0,-1,1)
    return np.column_stack((u,sign)).astype('<f')


class Mesh:
    def __init__(self):
        self.batches = defaultdict(lambda: defaultdict(lambda: ([],[])))
        self.objects = {}

    @property
    def section(self):
        return self._section

    @section.setter
    def section(self, name):
        self._section = name
        self.object('assembly', name.split(' | ')[-1])

    def object(self, key, name, pivot=None):
        """Start a movable assembly. Parts within it still batch by material."""
        self.current = (self.section, key)
        info = (name, pivot)
        if self.objects.setdefault(self.current, info) != info:
            raise ValueError(f'Conflicting part names or pivots for {self.current}')

    def face(self,m,pts,uv=None,normals=None,indices=None):
        if normals is None:
            n = unit(cross(sub(pts[1],pts[0]),sub(pts[-1],pts[0])))
            if length(n)<.9:
                return
            normals = [n]*len(pts)
        if uv is None:
            uv = [(0,1),(1,1),(1,0),(0,0)]
        if indices is None:
            indices = (0,1,2,0,2,3) if len(pts)==4 else (0,1,2)
        rows,ids = self.batches[self.current][m]
        offset = len(rows)
        rows.extend((*p,*n,*t) for p,n,t in zip(pts,normals,uv))
        ids.extend(i+offset for i in indices)

    def quad(self,mat,a,b,c,d,uv=None):
        self.face(mat,(a,b,c,d),uv)

    def box(self,mat,center,size,rot=(0,0,0),bevel=0):
        self.block(mat,center,size,rotation(rot),bevel)

    def beam(self,mat,p1,p2,width,depth=None):
        delta = sub(p2,p1)
        if length(delta)>1e-6:
            self.block(mat,mul(add(p1,p2),.5),(width,depth or width,length(delta)),axes(delta),0)

    def block(self,m,p,size,basis,bevel):
        half = [abs(x)*.5 for x in size]
        b = min(bevel,min(half)*.72)
        side = (-1,1)
        for i in range(3):
            j,k = (i+1)%3,(i+2)%3
            u,v = max(1,round(half[j]*1.13)),max(1,round(half[k]*1.13))
            for s in side:
                pts = []
                for x,y in ((-1,-1),(1,-1),(1,1),(-1,1)):
                    q = [0]*3
                    q[i],q[j],q[k] = s*half[i],x*s*(half[j]-b),y*(half[k]-b)
                    pts.append(world(p,basis,q))
                uv = [(0,v),(u,v),(u,0),(0,0)]
                if half[j]<half[k]:
                    uv = [(y,x) for x,y in uv]
                self.face(m,pts,uv)
        if not b:
            return
        # Cut the twelve edges, then close the eight three-way corners.
        edge = 'steel' if m in ('red','ochre','iron','teal','navy','olive') else m
        for i in range(3):
            j,k = (i+1)%3,(i+2)%3
            for x in side:
                for y in side:
                    pts = []
                    for h,off in ((-1,j),(-1,k),(1,k),(1,j)):
                        q = [0]*3
                        q[i],q[j],q[k] = h*(half[i]-b),x*(half[j]-b),y*(half[k]-b)
                        q[off]+=b*(x if off==j else y)
                        pts.append(world(p,basis,q))
                    self.face(edge,pts if x*y>0 else pts[::-1])
        for x in side:
            for y in side:
                for z in side:
                    pts = [world(p,basis,[s*(h-b*(i!=j)) for i,(s,h) in enumerate(zip((x,y,z),half))])
                           for j in range(3)]
                    self.face(edge,pts if x*y*z>0 else pts[::-1])

    def rings(self,m,centers,radii,frames,n,cap,sphere=None):
        pts,uv,normals,idx = [],[],[],[]
        for i,(p,r,(x,y,z)) in enumerate(zip(centers,radii,frames)):
            slope = (radii[0]-radii[1])/max(length(sub(*centers)),1e-6) if len(centers)==2 else 0.
            for j in range(n+1):
                a = tau*(j%n)/n
                v = add(mul(x,cos(a)),mul(y,sin(a)))
                pts.append(add(p,mul(v,r)))
                normals.append(unit(sub(pts[-1],sphere)) if sphere else unit(add(v,mul(z,slope))))
                uv.append((j/n,i/(len(centers)-1)))
                if i and j:
                    t = len(pts)-1
                    idx.extend((t-n-2,t-n-1,t,t-n-2,t,t-1))
        self.face(m,pts,uv,normals,idx)
        if cap:
            for end in (0,1):
                offset = (len(centers)-1)*(n+1)*end
                rim = pts[offset:offset+n]
                flat = [(.5+.5*cos(tau*j/n),.5+.5*sin(tau*j/n)) for j in range(n)]
                self.face(m,rim if end else rim[::-1],flat,
                          indices=[j for i in range(2,n) for j in (0,i-1,i)])

    def cyl(self,mat,p1,p2,r,n=12,r2=None):
        if length(sub(p2,p1))>1e-6:
            self.rings(mat,[p1,p2],[r,r if r2 is None else r2],
                       [axes(sub(p2,p1))]*2,n,True)

    def tube(self,mat,points,r,n=8):
        pts = []
        for p in points:
            if not pts or length(sub(p,pts[-1]))>1e-6:
                pts.append(p)
        if len(pts)<2:
            return
        loop = length(sub(pts[0],pts[-1]))<1e-6
        frames = []
        for i,p in enumerate(pts):
            a = pts[i-1] if i else pts[-2] if loop else p
            b = pts[i+1] if i<len(pts)-1 else pts[1] if loop else p
            z = unit(add(unit(sub(p,a)),unit(sub(b,p))))
            if length(z)<.9:
                z = unit(sub(p,a))
            x = unit(cross(frames[-1][1],z)) if frames else axes(z)[0]
            if length(x)<.9:
                x = axes(z)[0]
            frames.append((x,cross(z,x),z))
        if loop:
            frames[-1] = frames[0]
        self.rings(mat,pts,[r]*len(pts),frames,n,False)

    def torus(self,mat,center,normal,major,minor,n=24,k=6):
        x,y,z = axes(normal)
        dirs = [add(mul(x,cos(tau*i/n)),mul(y,sin(tau*i/n))) for i in range(n+1)]
        self.rings(mat,[add(center,mul(d,major)) for d in dirs],[minor]*(n+1),
                   [(z,d,cross(z,d)) for d in dirs],k,False)

    def ball(self,mat,center,r,n=16):
        a = [tau*(j/(n//2)-.5)/2 for j in range(n//2+1)]
        self.rings(mat,[add(center,(0,r*sin(t),0)) for t in a],[r*cos(t) for t in a],
                   [axes((0,1,0))]*len(a),n,False,center)

    def save(self,path,materials):
        blob = bytearray()
        views,accessors,images,textures,mats,meshes,nodes = [],[],[],[],[],[],[]
        doc = dict(asset=dict(version="2.0",generator="Badminton | Depot 02"),scene=0,
                   scenes=[dict(nodes=[])],nodes=nodes,meshes=meshes,materials=mats,
                   accessors=accessors,bufferViews=views,textures=textures,images=images)
        def view(data,target=None):
            views.append(dict(buffer=0,byteOffset=len(blob),byteLength=len(data)))
            if target:
                views[-1]['target'] = target
            blob.extend(data)
            blob.extend(bytes(-len(blob)%4))
            return len(views)-1

        def array(data,kind,pos=False):
            scalar = kind=='SCALAR'
            data = np.ascontiguousarray(data)
            acc = dict(bufferView=view(data.tobytes(),34963 if scalar else 34962),
                       count=len(data),type=kind,componentType=5125 if scalar else 5126)
            if pos:
                acc.update(min=data.min(axis=0).tolist(),max=data.max(axis=0).tolist())
            accessors.append(acc)
            return len(accessors)-1

        refs = {}
        def image(file):
            if file not in refs:
                refs[file] = len(images)
                images.append(dict(name=file.stem,mimeType='image/jpeg' if file.suffix=='.jpg' else 'image/png',
                                   bufferView=view(file.read_bytes())))
                textures.append(dict(source=refs[file]))
            return dict(index=refs[file])

        indices = {}
        def material(key):
            if key not in indices:
                indices[key] = len(mats)
                color,rough,metal,base,orm,norm,emit = materials[key]
                pbr = dict(baseColorFactor=[*color,1],metallicFactor=metal,roughnessFactor=rough)
                mat = dict(name=key,pbrMetallicRoughness=pbr,doubleSided=key in ('cloth','leather'))
                if base:
                    pbr['baseColorTexture'] = image(base)
                if orm:
                    pbr['metallicRoughnessTexture'] = image(orm)
                if norm:
                    mat['normalTexture'] = image(norm)
                if emit:
                    mat['emissiveFactor'] = list(emit)
                    if base:
                        mat['emissiveTexture'] = image(base)
                mats.append(mat)
            return indices[key]

        total = 0
        shared = {}
        for (section, key),batches in self.batches.items():
            name, pivot = self.objects[section, key]
            if pivot is None:
                xyz = np.concatenate([np.asarray(rows)[:, :3] for rows, _ in batches.values()])
                pivot = (xyz.min(axis=0) + xyz.max(axis=0)) * .5
            pivot = np.asarray(pivot, dtype=np.float64)
            parts = []
            digest = hashlib.sha256()
            for m,(rows,ids) in batches.items():
                a = np.array(rows,dtype=np.float64)
                tri = np.asarray(ids,dtype='<u4').reshape(-1,3)
                assert np.isfinite(a).all() and tri.max()<len(a), (section,m)
                v = a[tri,:3].astype('<f')
                area = np.linalg.norm(np.cross(v[:,1]-v[:,0],v[:,2]-v[:,0]),axis=1)
                tri = tri[area>1e-10]
                if not len(tri):
                    continue
                assert np.allclose(np.linalg.norm(a[:,3:6],axis=1),1,atol=1e-5), (section,m)
                # Rebase before float32 conversion so translated copies match.
                a[:,:3] = np.round(a[:,:3] - pivot, 10)
                a = a.astype('<f')
                a[a == 0] = 0
                digest.update(struct.pack('<III',material(m),len(a),len(tri)))
                digest.update(a)
                digest.update(tri)
                parts.append((m,a,tri))
                total += len(tri)
            if not parts:
                raise ValueError(f'Empty assembly {section} / {key}')
            fingerprint = digest.digest()
            extras = dict(section=section, editId=f'{section[:2]}-{key}')
            doc['scenes'][0]['nodes'].append(len(nodes))
            nodes.append(dict(name=name,mesh=shared.setdefault(fingerprint,len(meshes)),
                              translation=pivot.tolist(),extras=extras))
            if nodes[-1]['mesh'] < len(meshes):
                continue
            primitives = []
            for m,a,tri in parts:
                attrs = dict(POSITION=array(a[:,:3],'VEC3',True),NORMAL=array(a[:,3:6],'VEC3'),
                             TEXCOORD_0=array(a[:,6:],'VEC2'))
                if materials[m][5]:
                    attrs['TANGENT'] = array(tangents(a,tri),'VEC4')
                primitives.append(dict(attributes=attrs,indices=array(tri.flatten(),'SCALAR'),material=material(m)))
            meshes.append(dict(name=name,primitives=primitives))
        doc['buffers'] = [dict(byteLength=len(blob))]
        head = json.dumps(doc,separators=(',',':'),allow_nan=False).encode()
        head+=b' '*(-len(head)%4)
        with path.open('wb') as f:
            f.write(struct.pack('<4sIII4s',b'glTF',2,28+len(head)+len(blob),len(head),b'JSON'))
            f.write(head)
            f.write(struct.pack('<I4s',len(blob),b'BIN\0'))
            f.write(blob)
        print(path.name,len(nodes),'groups',len(mats),'materials',total,'triangles')
        return doc
