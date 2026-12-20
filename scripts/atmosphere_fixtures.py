"""Copy the game's particle shaders (and its shader model 3 M2 model shaders) (Shaders\\Vertex\\vs_2_0|vs_3_0\\CDiffuse_T1|Color_T1.bls,
Shaders\\Pixel\\ps_2_0|ps_3_0\\Combiners_Mod.bls) out of the client's MPQs into a folder,
for scripts\\atmosphere_offline_test.cpp (it patches every permutation in them).
Not committed: they are the client's files. Usage: atmosphere_fixtures.py OUTDIR [CLIENT_DATA]"""
import os, sys
sys.path.insert(0, r"C:\Projects\Gamedev\wow\tools\mpqpy")
from mpqread import MPQ

out = sys.argv[1]
data = sys.argv[2] if len(sys.argv) > 2 else r"C:\Projects\Gamedev\wow\clients\centurion\Data"
order = ["common.MPQ", "common-2.MPQ", "expansion.MPQ", "lichking.MPQ", "patch.MPQ", "patch-2.MPQ", "patch-3.MPQ"]
mpqs = [MPQ(os.path.join(data, f)) for f in order if os.path.exists(os.path.join(data, f))]
names = [f"Shaders\\Vertex\\{p}\\{n}.bls" for p in ("vs_2_0", "vs_3_0") for n in ("CDiffuse_T1", "Color_T1")]
names += [f"Shaders\\Pixel\\{p}\\Combiners_Mod.bls" for p in ("ps_2_0", "ps_3_0")]
# the M2 model shaders, for the fog on transparent draws (shader model 3 only)
MODEL_PS = ["Opaque", "Mod", "Mod2x", "Add", "Fade", "Opaque_Opaque", "Opaque_Mod", "Opaque_Mod2x", "Opaque_Add",
            "Opaque_AddNA", "Opaque_Mod2xNA", "Opaque_AddAlpha", "Mod_Opaque", "Mod_Mod", "Mod_Mod2x", "Mod_Add",
            "Mod_AddNA", "Mod_Mod2xNA", "Mod2x_Opaque", "Mod2x_Mod2x", "Mod2x_Add", "Add_Opaque", "Add_Mod",
            "Add_Mod2x", "Add_Add", "Opaque_Mod2xNA_Alpha", "Opaque_AddAlpha_Alpha"]
MODEL_VS = ["Diffuse_T1", "Diffuse_T2", "Diffuse_Env", "Diffuse_T1_T2", "Diffuse_T1_Env", "Diffuse_Env_T2",
            "Diffuse_Env_Env"]
names += [f"Shaders\\Pixel\\ps_3_0\\Combiners_{n}.bls" for n in MODEL_PS if n != "Mod"]
names += [f"Shaders\\Vertex\\vs_3_0\\{n}.bls" for n in MODEL_VS]
os.makedirs(out, exist_ok=True)
for n in names:
    for m in reversed(mpqs):
        if m.find(n) is not None:
            blob = m.extract(n)
            dst = os.path.join(out, n.split("\\")[2] + "_" + n.split("\\")[3])
            open(dst, "wb").write(blob)
            print(dst, len(blob))
            break
    else:
        print("missing", n)
