"""Example: python inspect_board.py data/rk3368_v1_0 --net VCC_IO"""
import argparse
from collections import Counter
from pathlib import Path
import easydrc as ed

parser = argparse.ArgumentParser()
source = parser.add_mutually_exclusive_group(required=True)
source.add_argument("board", nargs="?", type=Path)
source.add_argument("--instance")
source.add_argument("--instances", action="store_true")
parser.add_argument("--net")
parser.add_argument("--cli", type=Path)
parser.add_argument("--report", type=Path, help="Run the sample offline drill check and create a report")
args = parser.parse_args()


def inspect(ctx):
    print(f"Step {ctx.step}, revision {ctx.revision}, {len(ctx.layers())} layers")
    for layer in ctx.stackup():
        print(layer.name, layer.type, layer.thickness_mm, "mm")
    if args.net:
        net = ctx.nets.one(args.net)
        print(net)
        print(Counter(obj.type for obj in ctx.nets.members(net.id)))


if args.instances:
    for instance in ed.instances():
        print(instance)
elif args.instance:
    if args.report:
        parser.error("--report requires an offline board")
    with ed.connect(args.instance) as app, app.bind_active(capture_selection=True) as ctx:
        inspect(ctx)
        print("Selected objects:", len(ctx.selection()))
else:
    with ed.Engine(args.cli) as engine, engine.open_odb(args.board) as board:
        with board.bind() as ctx:
            inspect(ctx)
        if args.report:
            result = board.run_dfm(Path(__file__).with_name("drill.json"))
            result.export(args.report)
            print("Complete:", result.complete, "Passed:", result.passed)
