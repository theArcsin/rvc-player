import torch
import torch.nn as nn
from collections import Counter

from infer.lib.infer_pack.models_onnx import SynthesizerTrnMsNSFsidM

_CONFIG_LABELS = [
    "spec_channels",
    "segment_size",
    "inter_channels",
    "hidden_channels",
    "filter_channels",
    "n_heads",
    "n_layers",
    "kernel_size",
    "p_dropout",
    "resblock",
    "resblock_kernel_sizes",
    "resblock_dilation_sizes",
    "upsample_rates",
    "upsample_initial_channel",
    "upsample_kernel_sizes",
    "spk_embed_dim",
    "gin_channels",
    "sr",
]


def print_pth_file_info(cpt: dict, model_path: str) -> None:
    print()
    print("--- info read from .pth ---")
    print(f"file: {model_path}")
    print(f"top-level keys: {list(cpt.keys())}")

    for mk in ("version", "sr", "f0", "info"):
        if mk in cpt:
            print(f"  {mk}: {cpt[mk]!r}")
    for k in sorted(cpt.keys()):
        if k in ("weight", "config", "version", "sr", "f0", "info"):
            continue
        v = cpt[k]
        if isinstance(v, (str, int, float, bool)) or v is None:
            print(f"  {k}: {v!r}")

    cfg = cpt.get("config")
    if cfg is None:
        print("  (no config tuple in checkpoint)")
    else:
        print(f"config tuple (length {len(cfg)}); spk_embed_dim slot is patched from emb_g before export:")
        for i, val in enumerate(cfg):
            lab = _CONFIG_LABELS[i] if i < len(_CONFIG_LABELS) else f"extra[{i}]"
            print(f"  [{i}] {lab}: {val!r}")

    w = cpt.get("weight")
    if not isinstance(w, dict):
        print("  (no weight dict)")
        return

    tensors = [v for v in w.values() if torch.is_tensor(v)]
    n_params = sum(t.numel() for t in tensors)
    print(f"weight: {len(w)} tensors, {n_params:,} scalar parameters total")

    def show_shape(key: str) -> None:
        t = w.get(key)
        if torch.is_tensor(t):
            print(f"  {key}: {tuple(t.shape)}")

    show_shape("emb_g.weight")
    show_shape("enc_p.emb_phone.weight")
    show_shape("enc_p.emb_pitch.weight")

    ep = w.get("enc_p.emb_phone.weight")
    if torch.is_tensor(ep) and ep.ndim == 2:
        content_in = ep.shape[1]

    prefixes = Counter(k.split(".", 1)[0] for k in w)
    print(f"  weight tensor counts by top-level module: {dict(prefixes.most_common())}")

    print(
        "  (PyTorch call surface: net_g.forward(phone, phone_lengths, pitch, nsff0, g, rnd) -> audio; "
        "this .pth only stores state_dict + config, not ONNX I/O names.)"
    )


class SynthesizerOnnxFiveInput(nn.Module):
    def __init__(self, net_g: SynthesizerTrnMsNSFsidM):
        super().__init__()
        self.net_g = net_g

    def forward(self, feats, p_len, pitch, pitchf, sid):
        b = feats.size(0)
        t = feats.size(1)
        rnd = torch.randn(b, 192, t, dtype=feats.dtype, device=feats.device)
        return self.net_g(feats, p_len, pitch, pitchf, sid, rnd)


if __name__ == "__main__":
    ModelPath = "Female.pth"  
    ExportedPath = "Female.onnx" 
    cpt = torch.load(ModelPath, map_location="cpu")
    cpt["config"][-3] = cpt["weight"]["emb_g.weight"].shape[0] 
    version = cpt.get("version", "v1")
    vec_channels = 256 if version == "v1" else 768
    print_pth_file_info(cpt, ModelPath)

    test_feats = torch.rand(1, 200, vec_channels)
    test_p_len = torch.tensor([200]).long()
    test_pitch = torch.randint(size=(1, 200), low=5, high=255)
    test_pitchf = torch.rand(1, 200)
    test_sid = torch.LongTensor([0])

    device = "cpu"

    net_g = SynthesizerTrnMsNSFsidM(
        *cpt["config"], is_half=False, version=version
    )
    net_g.load_state_dict(cpt["weight"], strict=False)
    net_g.eval()
    wrapped = SynthesizerOnnxFiveInput(net_g).eval()

    input_names = ["feats", "p_len", "pitch", "pitchf", "sid"]
    output_names = ["audio"]

    torch.onnx.export(
        wrapped,
        (
            test_feats.to(device),
            test_p_len.to(device),
            test_pitch.to(device),
            test_pitchf.to(device),
            test_sid.to(device),
        ),
        ExportedPath,
        dynamic_axes={
            "feats": [1],
            "pitch": [1],
            "pitchf": [1],
        },
        do_constant_folding=False,
        opset_version=16,
        verbose=False,
        input_names=input_names,
        output_names=output_names,
    )

    print()
    print("--- export summary ---")
    print(f"checkpoint version: {version}  (content dim for feats: {vec_channels})")
    print(f"written: {ExportedPath}")
    print(f"ONNX input names (expected): {input_names}")
    print(f"ONNX output names (expected): {output_names}")
    try:
        import onnx

        model = onnx.load(ExportedPath)
        initializer_names = {init.name for init in model.graph.initializer}
        graph_in = [i.name for i in model.graph.input if i.name not in initializer_names]
        graph_out = [o.name for o in model.graph.output]
        print(f"ONNX graph inputs: {graph_in}")
        print(f"ONNX graph outputs: {graph_out}")
    except Exception as e:
        print(f"(optional) could not load onnx for I/O verify: {e}")
