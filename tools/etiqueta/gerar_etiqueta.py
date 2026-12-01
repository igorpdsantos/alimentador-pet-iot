"""Gera a etiqueta do alimentador e os adesivos do tubo para imprimir e colar (D21, D24).

A etiqueta tem dois QR codes que a câmera do celular lê direto:
  1. Wi-Fi: conecta na rede de configuração "Alimentador-xxxxxx" (senha PORTAL_PASS);
  2. App: abre o app já com o código de pareamento pf-xxxxxx-segredo preenchido.

Na mesma folha A4: adesivos decorativos para o tubo de PVC (Ø 101,6 mm, volta de 319 mm), nas cores do app.

As senhas vêm de firmware/include/secrets.h. A saída (tools/etiqueta/saida/) fica fora do git:
quem tem a etiqueta controla o alimentador.

Uso (na raiz do projeto):
  uv run --with segno python tools/etiqueta/gerar_etiqueta.py --id pf-a1b2c3

O device_id (pf-xxxxxx) aparece no portal de configuração e no log serial ("[net] device_id ...").
"""
import argparse
import html
import pathlib
import re
import shutil
import subprocess
import sys

import segno
from segno import helpers as segno_helpers

ROOT = pathlib.Path(__file__).resolve().parents[2]
SECRETS = ROOT / "firmware/include/secrets.h"
OUT = ROOT / "tools/etiqueta/saida"
APP_URL = "https://igorpdsantos.github.io/alimentador-pet-iot/app/"
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

LOGO = ("<svg viewBox='0 0 512 512' aria-hidden='true'><rect width='512' height='512' rx='112' fill='#0d6b5f'/>"
        "<g fill='#f6f3ee'><ellipse cx='190' cy='168' rx='38' ry='48'/><ellipse cx='322' cy='168' rx='38' ry='48'/>"
        "<ellipse cx='118' cy='262' rx='34' ry='42'/><ellipse cx='394' cy='262' rx='34' ry='42'/>"
        "<path d='M256 236c-62 0-104 78-104 118 0 38 40 50 104 50s104-12 104-50c0-40-42-118-104-118z'/></g></svg>")


# Cores do app (app/src/theme.css)
TEAL, CREAM, INK, FOOD, FOOD_SOFT = "#0d6b5f", "#f6f3ee", "#1f2421", "#b45309", "#fbecd9"
PAW = ("<ellipse cx='190' cy='168' rx='38' ry='48'/><ellipse cx='322' cy='168' rx='38' ry='48'/>"
       "<ellipse cx='118' cy='262' rx='34' ry='42'/><ellipse cx='394' cy='262' rx='34' ry='42'/>"
       "<path d='M256 236c-62 0-104 78-104 118 0 38 40 50 104 50s104-12 104-50c0-40-42-118-104-118z'/>")


def paw(x, y, size, color, rot=0):
    """Patinha (viewBox 512) posicionada em mm dentro de um SVG em mm."""
    k = size / 512
    return (f"<g transform='translate({x} {y}) rotate({rot} {size / 2} {size / 2}) scale({k})' fill='{color}'>{PAW}</g>")


def sticker(x, y, w, h, inner, cut=True):
    """Adesivo em (x, y) mm da página, com contorno tracejado de corte."""
    border = "outline:0.25mm dashed #9aa19d;outline-offset:1.2mm;" if cut else ""
    return (f"<svg class='st' style='left:{x}mm;top:{y}mm;width:{w}mm;height:{h}mm;{border}' "
            f"viewBox='0 0 {w} {h}'>{inner}</svg>")


def adesivos_html() -> str:
    """Adesivos do tubo, posicionados em volta da etiqueta (que fica em 0,0 com 95 × 64 mm)."""
    F = "font-family:-apple-system,Helvetica Neue,Arial,sans-serif"
    out = []
    # Selo redondo, ao lado da etiqueta
    d = 64; r = d / 2
    out.append(sticker(108, 0, d, d,
        f"<defs><path id='arc' d='M {r} {r} m -23.5 0 a 23.5 23.5 0 1 1 47 0 a 23.5 23.5 0 1 1 -47 0'/></defs>"
        f"<circle cx='{r}' cy='{r}' r='{r}' fill='{TEAL}'/>"
        f"<circle cx='{r}' cy='{r}' r='{r-2.2}' fill='none' stroke='{CREAM}' stroke-width='0.6'/>"
        f"<circle cx='{r}' cy='{r}' r='17.5' fill='{CREAM}'/>" + paw(r - 12.5, r - 13.5, 25, TEAL)
        + f"<text fill='{CREAM}' style='{F};font-weight:800;font-size:4.6px'>"
          f"<textPath href='#arc' textLength='146' lengthAdjust='spacing'>ALIMENTADOR DE PET • SISTEMAS AUTOMATIZADOS •</textPath></text>", cut=False))
    # Faixa vertical (frente do tubo, acima da bica)
    w, h = 36, 188
    out.append(sticker(0, 74, w, h,
        f"<rect width='{w}' height='{h}' rx='6' fill='{TEAL}'/>"
        f"<rect x='2' y='2' width='{w-4}' height='{h-4}' rx='4.5' fill='none' stroke='{CREAM}' stroke-width='0.6' opacity='.6'/>"
        + paw(8, 7, 20, CREAM)
        + f"<text transform='translate(23 33) rotate(90)' fill='{CREAM}' style='{F};font-weight:800;font-size:13.5px'>Alimentador de Pet</text>"
        + f"<text transform='translate(11 33) rotate(90)' fill='{CREAM}' opacity='.85' style='{F};font-weight:600;font-size:5.2px;letter-spacing:.6px'>DOSE POR PESO · IoT · ESP32</text>"
        + paw(13, 158, 10, FOOD_SOFT, 10) + paw(9, 171, 8, FOOD_SOFT, -12)))
    # Balão, lema e ossinho
    out.append(sticker(46, 74, 60, 36,
        f"<path d='M5 2h50a3 3 0 0 1 3 3v20a3 3 0 0 1-3 3H22l-9 7 2-7H5a3 3 0 0 1-3-3V5a3 3 0 0 1 3-3z' fill='{CREAM}' stroke='{TEAL}' stroke-width='1.2'/>"
        f"<text x='30' y='16.5' text-anchor='middle' fill='{TEAL}' style='{F};font-weight:800;font-size:6.6px'>Hora de comer!</text>"
        + paw(46, 19, 7, FOOD), cut=False))
    out.append(sticker(114, 76, 64, 14,
        f"<rect width='64' height='14' rx='7' fill='{FOOD}'/>"
        f"<text x='32' y='8.6' text-anchor='middle' fill='{CREAM}' style='{F};font-weight:700;font-size:4.5px'>Dose certa, na hora certa</text>", cut=False))
    bone = (f"<g fill='{FOOD}'><circle cx='6' cy='5.5' r='4.5'/><circle cx='6' cy='12.5' r='4.5'/>"
            f"<circle cx='34' cy='5.5' r='4.5'/><circle cx='34' cy='12.5' r='4.5'/><rect x='5' y='5' width='30' height='8' rx='2'/></g>")
    out.append(sticker(114, 96, 40, 18, bone, cut=False))
    out.append(sticker(160, 95, 20, 20, paw(0, 0, 20, TEAL, 15), cut=False))
    # Trilha de patinhas (subindo pelo tubo)
    for row in range(2):
        for col in range(5):
            color = TEAL if (row + col) % 2 == 0 else FOOD
            out.append(sticker(46 + col * 27, 120 + row * 26, 22, 22, paw(0, 0, 22, color, -12 if col % 2 else 12), cut=False))
    # Anéis do topo e da base: cada volta (319 mm) em 3 pedaços de 108 mm (sobra ~5 mm de emenda)
    sw, sh = 108, 12
    ring = (f"<rect width='{sw}' height='{sh}' fill='{TEAL}'/>"
            f"<rect width='{sw}' height='1.4' fill='{FOOD}'/><rect y='{sh-1.4}' width='{sw}' height='1.4' fill='{FOOD}'/>"
            + "".join(paw(3 + i * 12, 2.6, 6.8, CREAM, 90) for i in range(9)))
    for i in range(6):
        out.append(sticker(46, 175 + i * 15, sw, sh, ring))
    for i in range(3):
        out.append(sticker(162, 177 + i * 28, 17, 17, paw(0, 0, 17, FOOD if i % 2 else TEAL, 10 - i * 12), cut=False))
    return "".join(out)


def read_define(text: str, name: str) -> str:
    m = re.search(rf'#define\s+{name}\s+"([^"]*)"', text)
    if not m:
        sys.exit(f"{name} não encontrado em {SECRETS}")
    return m.group(1)


def qr_svg(qr: segno.QRCode) -> str:
    return qr.svg_inline(scale=1, border=0, dark="#1f2421", omitsize=True)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--id", required=True, help="device_id do alimentador, ex.: pf-a1b2c3")
    args = ap.parse_args()
    device_id = args.id.strip().lower()
    if not re.fullmatch(r"pf-[a-z0-9]{3,12}", device_id):
        sys.exit("O --id tem o formato pf-xxxxxx")

    secrets_h = SECRETS.read_text()
    secret = read_define(secrets_h, "PAIR_SECRET")
    portal_pass = read_define(secrets_h, "PORTAL_PASS")
    if "troque" in secret or "troque" in portal_pass:
        sys.exit("Preencha PAIR_SECRET e PORTAL_PASS em firmware/include/secrets.h antes de gerar a etiqueta")

    code = f"{device_id}-{secret}"
    ssid = f"Alimentador-{device_id[3:]}"
    wifi_qr = segno.make(segno_helpers.make_wifi_data(ssid=ssid, password=portal_pass, security="WPA"), error="m")
    app_qr = segno.make(f"{APP_URL}#codigo={code}", error="m")

    e = html.escape
    page = f"""<!doctype html>
<html lang="pt-BR"><head><meta charset="utf-8"><title>Etiqueta {e(device_id)}</title>
<style>
@page {{ size: A4; margin: 15mm; }}
* {{ box-sizing: border-box; }}
body {{ margin: 0; font: 9pt/1.3 -apple-system, "Helvetica Neue", Arial, sans-serif; color: #1f2421;
  -webkit-print-color-adjust: exact; print-color-adjust: exact; }}
.instr {{ font-size: 10pt; color: #5b625d; margin: 0 0 6mm; }}
.label {{ width: 95mm; height: 64mm; border: 0.3mm dashed #9aa19d; border-radius: 3mm; padding: 4mm;
  display: flex; flex-direction: column; gap: 2.5mm; }}
.top {{ display: flex; align-items: center; gap: 2.5mm; }}
.top svg {{ width: 8mm; height: 8mm; flex: none; }}
.top b {{ font-size: 11pt; }}
.top span {{ margin-left: auto; font: 600 9pt ui-monospace, Menlo, monospace; color: #0d6b5f; }}
.cols {{ display: grid; grid-template-columns: 1fr 1fr; gap: 3mm; flex: 1; }}
.col {{ display: flex; flex-direction: column; align-items: center; gap: 1.2mm; text-align: center; }}
.col svg {{ width: 24mm; height: 24mm; }}
.step {{ font-weight: 700; font-size: 8.5pt; }}
.kv {{ font-size: 7.5pt; color: #5b625d; line-height: 1.25; }}
.kv code {{ font: 600 7.5pt ui-monospace, Menlo, monospace; color: #1f2421; word-break: break-all; }}
.foot {{ font-size: 6.5pt; color: #5b625d; text-align: center; }}
@media print {{ .instr {{ display: none; }} }}
.sheet {{ position: relative; width: 180mm; height: 266mm; }}
.label {{ position: absolute; left: 0; top: 0; }}
.st {{ position: absolute; overflow: visible; }}
</style></head><body>
<p class="instr">Imprima em tamanho real (100%, sem "ajustar à página"), de preferência em papel adesivo (vinil
fosco resiste melhor). A etiqueta (canto de cima) recorta na linha tracejada; guarde uma cópia, quem tem
ela controla o alimentador. Adesivos do tubo: recorte rente ao desenho (tracejado nos retangulares). Anéis: três
pedaços fecham a volta do cano (319 mm), um anel no topo e outro na base. Faixa vertical na frente, acima da
bica (a janela da bica fica entre 14 e 20 cm de altura). Nada colado na bica nem perto da vasilha.</p>
<div class="sheet">
<div class="label">
  <div class="top">{LOGO}<b>Alimentador de Pet</b><span>{e(device_id)}</span></div>
  <div class="cols">
    <div class="col">
      {qr_svg(wifi_qr)}
      <div class="step">1. Configurar o Wi-Fi</div>
      <div class="kv">Rede <code>{e(ssid)}</code><br>Senha <code>{e(portal_pass)}</code></div>
    </div>
    <div class="col">
      {qr_svg(app_qr)}
      <div class="step">2. Abrir o app</div>
      <div class="kv">Código<br><code>{e(code)}</code></div>
    </div>
  </div>
  <div class="foot">Aponte a câmera do celular. Não divulgue: o código dá acesso ao alimentador.</div>
</div>
{adesivos_html()}
</div>
</body></html>
"""
    OUT.mkdir(parents=True, exist_ok=True)
    html_path = OUT / f"etiqueta-{device_id}.html"
    html_path.write_text(page)
    print(f"HTML: {html_path}")

    chrome = CHROME if pathlib.Path(CHROME).exists() else shutil.which("google-chrome") or shutil.which("chromium")
    if chrome:
        pdf_path = OUT / f"etiqueta-{device_id}.pdf"
        subprocess.run([chrome, "--headless=new", "--disable-gpu", "--no-pdf-header-footer",
                        f"--print-to-pdf={pdf_path}", html_path.as_uri()],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        print(f"PDF:  {pdf_path}")
    else:
        print("Chrome não encontrado: abra o HTML no navegador e imprima.")


if __name__ == "__main__":
    main()
