"""Frame 2 on a rented GPU or any ComfyUI with Qwen-Image 2.1: run.py <jobs.json: index -> prompt> <seed>."""
import json,os,shutil,time,urllib.request,sys
W='/workspace'; C='/opt/ComfyUI'; U='http://127.0.0.1:8188'
NEG="nsfw, nipples, explicit, extra limbs, extra fingers, deformed hands, blurry, text, watermark, background scenery"
def graph(im,prompt,seed,pre):
    return {"1":{"class_type":"UNETLoader","inputs":{"unet_name":"qwen_image_2.1_int8_convrot.safetensors","weight_dtype":"default"}},
    "2":{"class_type":"QwenImage21Cache","inputs":{"model":["1",0],"device":"auto","dtype":"default"}},
    "3":{"class_type":"CLIPLoader","inputs":{"clip_name":"qwen3vl_8b_int8_convrot.safetensors","type":"qwen_image","device":"default"}},
    "4":{"class_type":"VAELoader","inputs":{"vae_name":"qwen_image_2.1_vae_bf16.safetensors"}},
    "L0":{"class_type":"LoadImage","inputs":{"image":im}},
    "5":{"class_type":"TextEncodeQwenImage21","inputs":{"clip":["3",0],"vae":["4",0],"prompt":prompt,"negative_prompt":NEG,"resolution":1024,"images.image_1":["L0",0]}},
    "6":{"class_type":"KSampler","inputs":{"model":["2",0],"positive":["5",0],"negative":["5",1],"latent_image":["5",2],"seed":seed,"steps":40,"cfg":1.0,"sampler_name":"euler","scheduler":"simple","denoise":1.0}},
    "7":{"class_type":"VAEDecode","inputs":{"samples":["6",0],"vae":["4",0]}},"8":{"class_type":"SaveImage","inputs":{"images":["7",0],"filename_prefix":pre}}}
def get(p,d=None):
    r=urllib.request.Request(U+p,data=json.dumps(d).encode() if d is not None else None,headers={'Content-Type':'application/json'}); return json.load(urllib.request.urlopen(r,timeout=60))
jobs=json.load(open(sys.argv[1])); seed=int(sys.argv[2]); os.makedirs(W+'/out',exist_ok=True)
for k,p in jobs.items():
    o=f'{W}/out/{k}_s{seed}.png'
    if os.path.exists(o): continue
    shutil.copy(f'{W}/in/{k}.png',f'{C}/input/{k}.png'); t=time.time()
    pid=get('/prompt',{"prompt":graph(f'{k}.png',p,seed,f'f{k}')})['prompt_id']
    while True:
        h=get('/history/'+pid)
        if pid in h: break
        time.sleep(.5)
    im=[x for n in h[pid]['outputs'].values() for x in n.get('images',[])]
    if not im: print(k,'FALHOU',json.dumps(h[pid]['status'])[:600],flush=True); continue
    shutil.copy(os.path.join(C,'output',im[0].get('subfolder',''),im[0]['filename']),o+'.t'); os.replace(o+'.t',o); print(k,seed,round(time.time()-t,1),flush=True)
print('TERMINOU',flush=True)
