"""Run opt-in hardware checks through the running local Studio server."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from urllib.request import Request, urlopen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--http-port", type=int, default=8765)
    args = parser.parse_args()

    def api(path, **body):
        req = Request(f"http://127.0.0.1:{args.http_port}/api/{path}",
                      data=json.dumps(body).encode() if body else None,
                      headers={"Content-Type": "application/json"})
        with urlopen(req, timeout=90) as response:
            return json.load(response)

    def check(condition, label):
        if not condition:
            raise RuntimeError(label)
        print("PASS", label, flush=True)

    check(api("hello")["connected"], "Board online")
    try:
        for n in (2, 9, 10, 11, 12):
            q = n - 1
            ops = [{"op": 4, "target": 0}] + [
                {"op": 1, "target": t, "ctrl": 1} for t in range(1, n)]
            if n > 9:
                ops += [{"op": 1, "target": 1, "ctrl": 1 << q},
                        {"op": 9, "target": q, "swap": 1, "ctrl": 1},
                        {"op": 7, "target": 1}, {"op": 4, "target": q}]
            result = api("quantum/verify", n_qubits=n, uops=ops)
            check(result["checked"] == 1 << n and result["bit_exact_fpga_vs_esp32"]
                  and result["fpga_max_err_vs_f64"] < 0.001, f"{n}q full-state FPGA / MCU / f64")
        dense = api("quantum/run", backend="fpga", n_qubits=9, shots=1024, seed=42,
                    uops=[dict(op=4, target=q) for q in range(9)])
        check(dense["active_states"] == 512 and dense["other_shots"] == 904
              and sum(x["shots"] for x in dense["states"]) + dense["other_shots"] == 1024,
              "All 512 outcomes and 1,024 shots accounted for")

        # Two browser tabs sharing one state buffer must receive their own results.
        with ThreadPoolExecutor(max_workers=2) as pool:
            requests = [pool.submit(api, "quantum/run", backend="tiled", n_qubits=10,
                                    uops=[dict(op=1, target=q)]) for q in (0, 9)]
            check(all(req.result()["distribution"][1 << q] == 1
                      for req, q in zip(requests, (0, 9))), "Concurrent tiled readbacks")
        for q in (9, 10, 11):
            result = api("quantum/run", backend="tiled", n_qubits=q+1,
                         uops=[dict(op=1, target=0, ctrl=1 << q)])
            check(result["distribution"][0] == 1, f"q{q} inactive control preserved")
        result = api("quantum/run", backend="fpga", n_qubits=2,
                     uops=[dict(op=1, target=1)]*64)
        check(result["distribution"][0] == 1, "64-operation circuit")
        result = api("mlkem/run", mul=13, add=7)
        check(result["ntt_mismatches"] == result["roundtrip_mismatches"] == 0, "NTT and INTT")
        for i in range(3):
            result = api("mlkem/kem", param_id=i, mode="compare", tamper=True)
            check(result["paired_match"] and all(result[k]["ss_match"] and result[k]["fo_rejected"]
                  for k in ("sw", "hw")), result["hw"]["param_name"] + " paired demo")
        result = api("pqc/hybrid", param_id=1)
        check(result["hybrid_match"] and result["client_material_bytes"] == 1216, "Hybrid agreement")
        result = api("slhdsa/demo", message="Quantum Shrike hardware regression")
        check(result["verify_ok"] and result["tamper_rejected"], "SLH-DSA sign and verify")
    finally:
        if api("hello").get("fpga") != 81:
            api("load", personality="quantum")
    check(api("hello").get("fpga") == 81, "Quantum image restored")


if __name__ == "__main__":
    main()
