import UnityPy, sys, collections, os
sys.stdout.reconfigure(encoding='utf-8')
d=sys.argv[1]
env=UnityPy.load(*[os.path.join(d,f) for f in ['globalgamemanagers','globalgamemanagers.assets','level0','resources.assets','sharedassets0.assets']])
types=collections.Counter(); plats=collections.Counter(); texfmt=collections.Counter(); shaders=0
for obj in env.objects:
    t=obj.type.name; types[t]+=1
    if t=='Shader':
        try:
            tree=obj.read_typetree()
            p=tree.get('platforms'); 
            if p is not None: plats[tuple(p)]+=1
            shaders+=1
        except Exception as e: plats['ERR '+str(e)[:40]]+=1
    if t=='Texture2D':
        try: texfmt[obj.read().m_TextureFormat.name]+=1
        except Exception as e: texfmt['ERR']+=1
print(types.most_common(25)); print('shaders',shaders, plats.most_common(10)); print(texfmt.most_common())
for f in env.files.values():
    try: print(f.name, getattr(f,'target_platform',None), getattr(f,'version',None))
    except: pass
