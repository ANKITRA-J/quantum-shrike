"""Optional, offline Qiskit statevector cross-check for Studio circuits."""
import json
from pathlib import Path
import subprocess
import sys
import threading

from sqc_proto import QMicroOp as Op, validate_circuit


def statevector(n, ops):
    validate_circuit(n, ops)
    try:
        from qiskit import QuantumCircuit
        from qiskit.circuit import library as gates
        from qiskit.quantum_info import Statevector
    except ImportError as exc:
        raise RuntimeError("Install host/requirements-qiskit.txt in Studio's Python environment") from exc

    constructors = {
        Op.H: gates.HGate, Op.X: gates.XGate, Op.Y: gates.YGate, Op.Z: gates.ZGate,
        Op.S: gates.SGate, Op.SDG: gates.SdgGate, Op.T: gates.TGate, Op.TDG: gates.TdgGate,
        Op.SWAP: gates.SwapGate,
    }
    circuit = QuantumCircuit(n)
    for op in ops:
        code = Op(op["op"])
        if code == Op.INIT_ZERO:
            circuit = QuantumCircuit(n)
            continue
        if code == Op.NOP:
            continue
        controls = [q for q in range(n) if op.get("ctrl", 0) & (1 << q)]
        targets = [op.get("target", 0)]
        if code == Op.SWAP:
            targets.append(op["swap"])
        gate = constructors[code]()
        if controls:
            gate = gate.control(len(controls))
        circuit.append(gate, controls + targets)
    return Statevector.from_instruction(circuit).data.tolist()


# The optional native libraries run outside the long-lived serial server.
_worker = threading.Lock()


def compare_isolated(n, ops):
    validate_circuit(n, ops)
    with _worker:
        try:
            result = subprocess.run(
                [sys.executable, "-B", str(Path(__file__).resolve())],
                input=json.dumps([n, ops]), text=True, capture_output=True, timeout=30,
            )
        except subprocess.TimeoutExpired as exc:
            raise RuntimeError("Qiskit took over 30 seconds. Studio remains connected.") from exc
    if result.returncode:
        raise RuntimeError(f"Qiskit worker exited with status {result.returncode}")
    report = json.loads(result.stdout)
    if "error" in report:
        raise RuntimeError(report["error"])
    return report


if __name__ == "__main__":
    from studio_server import sim_f64_state

    try:
        width, gates = json.load(sys.stdin)
        vector = statevector(width, gates)
        reference = sim_f64_state(width, gates)
        if len(vector) != len(reference):
            raise ValueError("Incomplete Qiskit state")
        error = max(abs(a - b) for a, b in zip(vector, reference))
        print(json.dumps(dict(checked=len(vector), max_error=error, match=error < 1e-9)))
    except Exception as exc:
        print(json.dumps({"error": str(exc)}))
