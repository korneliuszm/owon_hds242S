"""The firmware can shorten any page to fit the SCPI response buffer."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))
from hds25s import HDS25S
from mbdiag import rows, COLUMNS


class Fake:
    mbdiag_rows = HDS25S.mbdiag_rows
    mbdiag = HDS25S.mbdiag

    def query(self, cmd):
        assert cmd.startswith(":DEC:MODB:DIAG:")
        action = cmd.split(":")[-1]
        if action == "LIST?":
            return "1"
        if action == "DEV? 1":
            return ",".join(["1"] * 32)
        if action == "TIM? 1":
            return "0,NA,NA,NA,NA,0,0,0,0,0,0"
        return {
            "MAP? 1,HOLD,0,8": "1,0,1,1,1,1,1,1,0,123,R,0,NA,-;1,0,2,2,2,2,2,1,0,456,R,0,NA,-",
            "MAP? 1,HOLD,2,8": "1,0,3,NA,NA,NA,NA,0,0,0,?,1,NA,?",
            "MAP? 1,HOLD,3,8": "NONE",
            "MAP? 1,INPUT,0,8": "NONE",
            "ERR? 0,8": "1,1,8,1,2,0,0,1,3,0,0,0,1,1,0",
            "ERR? 1,8": "NONE",
        }[action]


for name, columns in COLUMNS.items():
    data = list(rows(Fake(), name))
    assert data and all(len(row) == len(columns.split()) for row in data)
    if name == "map":
        assert [r[2] for r in data] == ["1", "2", "3"]
