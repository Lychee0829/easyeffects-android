#!/usr/bin/env python3
"""Generate the tiny synthetic SOFA files used by tests/test_convolver.cpp.

Requires h5py + numpy. The files are committed in this directory so the host
tests do not need Python; rerun this script only if the layout has to change.

  synthetic_hrtf_e1.sofa         SimpleFreeFieldHRIR, M=4, R=2, E=1, N=16
  synthetic_true_stereo_e2.sofa  GeneralFIR,         M=3, R=2, E=2, N=16

All sample rates are 48000 Hz so the engine can use the kernels without
resampling. Every measurement has a distinct amplitude scale (m+1) and the four
true-stereo channels put their impulses at distinct sample indices so the tests
can verify measurement selection and channel mapping.
"""
import numpy as np
import h5py

PREFIX = "This is a netCDF dimension but not a netCDF variable."


def fixed(obj, name, value):
    """Write a fixed-length (non-vlen) string attribute, as libmysofa expects."""
    if isinstance(value, str):
        value = value.encode("ascii")
    obj.attrs.create(name, np.array(value, dtype="S%d" % len(value)))


def make_dimensions(f, sizes):
    dims = {}
    for name, size in sizes.items():
        ds = f.create_dataset(name, data=np.arange(size, dtype=np.float32))
        ds.make_scale(PREFIX + f"{size:10d}")
        dims[name] = ds
    return dims


def attach(ds, dims, names):
    for i, name in enumerate(names):
        ds.dims[i].attach_scale(dims[name])


def write_common(f, dims, conventions, ir, rate, receiver_position, emitter_position,
                 source_position):
    m_count = source_position.shape[0]
    r_count = receiver_position.shape[0]
    e_count = emitter_position.shape[0]
    n_count = ir.shape[-1]

    ds = f.create_dataset("Data.IR", data=ir.astype(np.float64))
    attach(ds, dims, ["M", "R", "E", "N"] if ir.ndim == 4 else ["M", "R", "N"])

    ds = f.create_dataset("Data.SamplingRate", data=np.array([rate], dtype=np.float64))
    attach(ds, dims, ["I"])
    fixed(ds, "Units", "hertz")

    ds = f.create_dataset("Data.Delay", data=np.zeros((1, r_count), dtype=np.float64))
    attach(ds, dims, ["I", "R"])
    fixed(ds, "Units", "second")

    ds = f.create_dataset("SourcePosition", data=source_position.astype(np.float64))
    attach(ds, dims, ["M", "C"])
    fixed(ds, "Type", "spherical")
    fixed(ds, "Units", "degree, degree, meter")

    ds = f.create_dataset("ReceiverPosition", data=receiver_position.astype(np.float64))
    attach(ds, dims, ["R", "C", "I"])
    fixed(ds, "Type", "cartesian")
    fixed(ds, "Units", "meter")

    ds = f.create_dataset("EmitterPosition", data=emitter_position.astype(np.float64))
    attach(ds, dims, ["E", "C", "I"])
    fixed(ds, "Type", "cartesian")
    fixed(ds, "Units", "meter")

    ds = f.create_dataset("ListenerPosition", data=np.zeros((1, 3), dtype=np.float64))
    attach(ds, dims, ["I", "C"])
    fixed(ds, "Type", "cartesian")
    fixed(ds, "Units", "meter")

    ds = f.create_dataset("ListenerView", data=np.array([[1.0, 0.0, 0.0]], dtype=np.float64))
    attach(ds, dims, ["I", "C"])
    fixed(ds, "Type", "cartesian")
    fixed(ds, "Units", "meter")

    ds = f.create_dataset("ListenerUp", data=np.array([[0.0, 0.0, 1.0]], dtype=np.float64))
    attach(ds, dims, ["I", "C"])
    fixed(ds, "Type", "cartesian")
    fixed(ds, "Units", "meter")

    fixed(f, "Conventions", "SOFA")
    fixed(f, "Version", "2.0")
    fixed(f, "SOFAConventions", conventions)
    fixed(f, "SOFAConventionsVersion", "1.0")
    fixed(f, "DataType", "FIR")
    fixed(f, "Title", "easyeffects-android convolver test data")
    fixed(f, "License", "MIT")
    fixed(f, "ApplicationName", "easyeffects-android tests")
    fixed(f, "ApplicationVersion", "1.0")
    fixed(f, "History", "")


def write_e1(path):
    m_count, r_count, n_count = 4, 2, 16
    with h5py.File(path, "w", libver="latest") as f:
        dims = make_dimensions(f, {
            "I": 1, "C": 3, "R": r_count, "E": 1, "N": n_count, "M": m_count})
        # Measurements: (0,0,1), (90,0,1), (0,45,1), (0,0,2)
        source = np.array([
            [0.0, 0.0, 1.0],
            [90.0, 0.0, 1.0],
            [0.0, 45.0, 1.0],
            [0.0, 0.0, 2.0],
        ])
        ir = np.zeros((m_count, r_count, n_count))
        for m in range(m_count):
            scale = float(m + 1)
            ir[m, 0, 1] = 1.0 * scale   # L: receiver 0
            ir[m, 1, 2] = 2.0 * scale   # R: receiver 1
        receiver = np.array([[[0.0], [-0.09], [0.0]], [[0.0], [0.09], [0.0]]])
        emitter = np.zeros((1, 3, 1))
        write_common(f, dims, "SimpleFreeFieldHRIR", ir, 48000,
                     receiver, emitter, source)


def write_e2(path):
    m_count, r_count, e_count, n_count = 3, 2, 2, 16
    with h5py.File(path, "w", libver="latest") as f:
        dims = make_dimensions(f, {
            "I": 1, "C": 3, "R": r_count, "E": e_count, "N": n_count, "M": m_count})
        # Measurements: (0,0,1), (90,0,1), (0,45,1)
        source = np.array([
            [0.0, 0.0, 1.0],
            [90.0, 0.0, 1.0],
            [0.0, 45.0, 1.0],
        ])
        ir = np.zeros((m_count, r_count, e_count, n_count))
        for m in range(m_count):
            scale = float(m + 1)
            ir[m, 0, 0, 1] = 1.0 * scale   # r0,e0 = L  (LL)
            ir[m, 1, 0, 2] = 2.0 * scale   # r1,e0 = LR (input L -> output R)
            ir[m, 0, 1, 3] = 3.0 * scale   # r0,e1 = RL (input R -> output L)
            ir[m, 1, 1, 4] = 4.0 * scale   # r1,e1 = R  (RR)
        receiver = np.array([[[0.0], [-0.09], [0.0]], [[0.0], [0.09], [0.0]]])
        emitter = np.array([[[0.0], [0.1], [0.0]], [[0.0], [-0.1], [0.0]]])
        write_common(f, dims, "GeneralFIR", ir, 48000,
                     receiver, emitter, source)


if __name__ == "__main__":
    import os
    here = os.path.dirname(os.path.abspath(__file__))
    write_e1(os.path.join(here, "synthetic_hrtf_e1.sofa"))
    write_e2(os.path.join(here, "synthetic_true_stereo_e2.sofa"))
    print("wrote synthetic SOFA files in", here)
