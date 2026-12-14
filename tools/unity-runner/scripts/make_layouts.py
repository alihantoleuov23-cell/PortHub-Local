"""Write the patcher's type layouts (patcher/layouts-<version>.json) for one Unity version, from UnityPy's type database.
usage: make_layouts.py UNITY_VERSION OUT.json [CLASS ...]

Player builds strip type trees from their serialized files, so the patcher reads objects by these layouts:
[type, name, byteSize, metaFlags, children] per node, as UnityPy's TypeTreeNode has them. layouts-2022.3.json was
made with 2022.3.4f1 and layouts-2021.3.json with 2021.3.20f1."""
import json, sys
from UnityPy.enums import ClassIDType
from UnityPy.helpers import Tpk

DEFAULT = ['AudioManager', 'Shader', 'Material', 'PlayerSettings', 'BuildSettings']

def node(n):
    return [n.m_Type, n.m_Name, n.m_ByteSize, n.m_MetaFlag, [node(c) for c in n.m_Children]]

def main():
    version, out = sys.argv[1], sys.argv[2]
    classes = sys.argv[3:] or DEFAULT
    from UnityPy.helpers.UnityVersion import UnityVersion
    v = UnityVersion.from_str(version)
    layouts = {c: node(Tpk.get_typetree_node(ClassIDType[c], v)) for c in classes}
    with open(out, 'w') as f:
        json.dump(layouts, f, separators=(', ', ': '))
    print(out, ':', ', '.join(classes))

if __name__ == '__main__':
    main()
