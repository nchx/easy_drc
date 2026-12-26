"""Independent package checks for the two repository boards.
Run Workspace.FabricationSamples and Render.AllCopperSpatialViews first.
Requires Pillow, OpenCV, NumPy. The rasterizer accepts only the writer's subset.
"""
from collections import Counter
import csv
from decimal import Decimal, ROUND_HALF_UP
import hashlib
import json
from math import atan2, cos, hypot, pi, sin
from pathlib import Path
import re
import subprocess
from zipfile import ZipFile

import cv2
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SPATIAL = ROOT / 'build/gerber-render/spatial'
OUTPUT = ROOT / 'build/fab-check'
OUTPUT.mkdir(exist_ok=True)


def nm(s, quantum=1):
    return int((Decimal(s)*1000000/quantum).quantize(Decimal('1'), rounding=ROUND_HALF_UP))*quantum


def source_hits(folder):
    drill = folder / 'steps/pcb/layers/drill'
    f = drill / 'features'
    if not f.exists() and f.with_suffix('.Z').is_file():
        data = subprocess.check_output(['7z','x','-so',str(f.with_suffix('.Z'))]).decode('ascii').splitlines()
    else:
        data = (f/'features' if f.is_dir() else f).read_text().splitlines()
    factor = {'UNITS=MM': Decimal(1), 'UNITS=INCH': Decimal('25.4')}[data[0]]
    tools = []
    tool_text = (drill/'tools').read_text()
    assert tool_text.splitlines()[0] == data[0]
    for tool in re.findall(r'TOOLS\s*\{([^}]+)\}', tool_text):
        fields = dict(re.findall(r'(\w+)=(\S+)', tool))
        assert fields['TYPE'] in ['PLATED','NON_PLATED','VIA']
        tools.append((Decimal(fields['FINISH_SIZE'])*factor*1000, fields['TYPE'] != 'NON_PLATED'))
    pads, result = {}, Counter()
    for line in data:
        p = line.split(';')[0].split()
        if line.startswith('$'):
            assert p[1].startswith('r')
            pads[p[0][1:]] = int((Decimal(p[1][1:])*factor*1000).quantize(Decimal('1'),rounding=ROUND_HALF_UP))
        elif line.startswith(('P ', 'L ')):
            n = 3 if p[0] == 'P' else 5
            assert p[n+1] == 'P'
            diameter = pads[p[n]]
            choices = {plated for size, plated in tools if abs(size-diameter) <= 5}
            assert len(choices) == 1
            points = tuple(sorted((nm(Decimal(p[i])*factor,2),nm(Decimal(p[i+1])*factor,2)) for i in range(1,n,2)))
            result[choices.pop(),diameter,points] += 1
    return result


def exported_hits(z, nc):
    result = Counter()
    for entry in nc:
        lines = z.read(entry['file']).decode('ascii').splitlines()
        assert lines[0] == 'M48' and lines[-1] == 'M30' and 'METRIC' in lines and 'G90' in lines
        tools = {}
        count = [0, 0]
        for line in lines:
            if line.startswith('T'):
                if 'C' in line:
                    code, size = line.split('C')
                    tools[code] = nm(size)
                else:
                    diameter = tools[line]
            elif line.startswith('X'):
                points = tuple(sorted((nm(x), nm(y)) for x,y in re.findall(r'X(-?[\d.]+)Y(-?[\d.]+)',line)))
                assert len(points) == 1 + line.count('G85')
                result[entry['plated'], diameter, points] += 1
                count[len(points)-1] += 1
            else:
                assert line.startswith(';') or line in ['M48','M30','G90','G05','METRIC','%'], line
        assert count == [entry['holes'],entry['slots']]
    return result


def raster(data, camera):
    # Use the same subpixel samples for fills and traces. OpenCV's stroke
    # routine otherwise rounds thin traces up to an odd number of samples.
    ss = 8
    scale = float(camera['scale'])*ss
    dx = 640*ss - float(camera['x'])*scale - .5
    dy = 360*ss + float(camera['y'])*scale - .5
    k = scale / 1e6
    mask = np.zeros((720*ss,1280*ss),np.uint8)
    apertures = {}
    region = None
    color = 255
    mode = 1
    def pix(x,y):
        return round(dx+x*k),round(dy-y*k)

    def capsule(ax,ay,bx,by,r):
        cx,cy = dx+ax*k,dy-ay*k
        vx,vy = (bx-ax)*k,(ay-by)*k
        x0 = max(0,int(min(cx,cx+vx)-r))
        y0 = max(0,int(min(cy,cy+vy)-r))
        x1 = min(mask.shape[1],int(max(cx,cx+vx)+r)+1)
        y1 = min(mask.shape[0],int(max(cy,cy+vy)+r)+1)
        if x0 >= x1 or y0 >= y1: return
        rx = np.arange(x0,x1)[None,:]-cx
        norm = vx*vx + vy*vy
        for i in range(y0,y1,64):
            j = min(i+64,y1)
            ry = np.arange(i,j)[:,None]-cy
            t = np.clip((rx*vx+ry*vy)/norm,0,1) if norm else 0
            inside = (rx-t*vx)**2+(ry-t*vy)**2 <= r*r
            mask[i:j,x0:x1][inside] = color
    for line in data.decode('ascii').splitlines():
        if line.startswith('%ADD'):
            m = re.fullmatch(r'%ADD(\d+)([CR]),([\d.]+)(?:X([\d.]+))?\*%',line)
            assert m, line
            code, kind, w, h = m.groups()
            apertures[int(code)] = kind,float(w)*scale,float(h or w)*scale
        elif line.startswith('D'):
            kind,w,h = apertures[int(line[1:-1])]
        elif line in ('%LPD*%', '%LPC*%'):
            color = 255 if line == '%LPD*%' else 0
        elif line == 'G36*':
            assert region is None
            region = []
        elif line == 'G37*':
            assert len(region) >= 4 and region[0] == region[-1]
            cv2.fillPoly(mask,[np.asarray(region,np.int32)],color)
            region = None
        elif line in ('G01*','G02*','G03*'):
            mode = int(line[1:3])
        elif line.startswith('X'):
            op = int(line[-2])
            coords = line[1:-4]
            xy, _, ij = coords.partition('I')
            x,y = map(int,xy.split('Y'))
            pt = pix(x,y)
            if region is not None:
                assert mode == 1 and op == (1 if region else 2)
                region.append(pt)
            elif op == 3:
                if kind == 'C':
                    capsule(x,y,x,y,w/2)
                else:
                    cv2.rectangle(mask,(pt[0]-round(w/2),pt[1]-round(h/2)),
                                  (pt[0]+round(w/2),pt[1]+round(h/2)),color,-1)
            elif op == 1:
                assert kind == 'C'
                width = max(1,round(w)-1)
                if mode == 1:
                    capsule(px,py,x,y,w/2)
                else:
                    i,j = map(int,ij.split('J'))
                    cx,cy = px+i,py+j
                    radius = hypot(i,j)
                    start = atan2(-j,-i)
                    sweep = (atan2(y-cy,x-cx)-start) % (2*pi)
                    if mode == 2: sweep -= 2*pi
                    points = [pix(cx+radius*cos(a),cy+radius*sin(a)) for a in np.linspace(start,start+sweep,513)]
                    cv2.polylines(mask,[np.asarray(points,np.int32)],False,color,width)
            else:
                assert op == 2
            px,py = x,y
        else:
            assert line in ('%FSLAX46Y46*%','%MOMM*%','G75*','M02*') or line.startswith(('%TF.','G04 ')),line
    assert region is None and line == 'M02*'
    return cv2.resize(mask,(1280,720),interpolation=cv2.INTER_AREA)


def main():
    with open(SPATIAL/'frames.csv',encoding='utf-8-sig') as csvfile:
        cameras = {(row['board'],row['layer']):row for row in csv.DictReader(csvfile) if row['view']=='full'}
    report = []
    for item in json.loads((ROOT/'build/fab-local/results.json').read_text(encoding='utf8')):
        folder = Path(item['source'])
        board = folder.name
        with ZipFile(item['package']) as z:
            manifest = json.loads(z.read('fabrication.json'))
            assert len(z.namelist()) == len(manifest['files'])+1
            for f in manifest['files']:
                assert hashlib.sha256(z.read(f['file'])).hexdigest() == f['sha256']
            expected = source_hits(folder)
            actual = exported_hits(z, manifest['drill_files'])
            print(board, 'holes + slots', actual.total(), 'missing', (expected-actual).total(), 'extra', (actual-expected).total(),flush=True)
            assert actual.total() == item['drills'] and actual == expected, (list((expected-actual).items())[:3],list((actual-expected).items())[:3])
            for row in manifest['image_map']:
                layer = row['source']
                if '-Copper-' not in row['file']: continue
                raw = z.read(row['file'])
                assert b'%TF.FileFunction,Copper,' in raw and b'%TF.FilePolarity,Positive*%' in raw
                image = raster(raw,cameras[board,layer])
                coverage = np.array(Image.open(SPATIAL/f'{board}-{layer}-full.png'))[:,:,0].copy()
                ref = coverage > 115
                result = image > 127
                # Count material more than one camera pixel from any counterpart.
                kernel = np.ones((3,3),np.uint8)
                missing = ref & (cv2.dilate(image,kernel)==0)
                # Compare each solid pixel to the other side's original coverage
                # (including anti-aliased edges) in both directions.
                extra = result & (cv2.dilate(coverage,kernel)==0)
                binary_extra = result & (cv2.dilate(ref.astype(np.uint8),kernel)==0)
                binary_missing = ref & (cv2.dilate(result.astype(np.uint8),kernel)==0)
                score = float((ref & result).sum()/(ref | result).sum())
                metrics = dict(board=board,layer=layer,iou=score,missing=int(missing.sum()),extra=int(extra.sum()),
                               binary_extra=int(binary_extra.sum()),binary_missing=int(binary_missing.sum()))
                print(metrics,flush=True)
                report.append(metrics)
                Image.fromarray(image).save(OUTPUT/f'{board}-{layer}.png')
                Image.fromarray(np.stack([ref,result,result],axis=2).astype(np.uint8)*255).save(OUTPUT/f'{board}-{layer}-overlay.png')
    (OUTPUT/'comparison.json').write_text(json.dumps(report,indent=2))
    assert len(report)==8
    assert all(r['iou']>.90 and r['extra']==0 and r['missing']==0 for r in report)


if __name__ == '__main__':
    main()
