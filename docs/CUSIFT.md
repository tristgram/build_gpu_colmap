# cusift in this COLMAP

SiftGPU, COLMAP's own way to find and match picture features on the graphics
card, may not be used commercially. This branch builds COLMAP 4.1.1 without it
and adds cusift, which does the same work on NVIDIA cards under the MIT license.

## Where it comes from

| Part | From | License |
|---|---|---|
| cusift and its connection to COLMAP | [COLMAP pull request 4971](https://github.com/colmap/colmap/pull/4971), commit `7a05c142320b0f271d089e2d842483743e6be5f6`, by Yonatan Simson. It was closed without being merged. | cusift: MIT. Changes in COLMAP: BSD-3-Clause |
| Frame of the CUDA code | [CudaSift](https://github.com/Celebrandil/CudaSift), commit `ed5ef54c67354959e3d5fa829d30de5b278b4d62`, by Mårten Björkman | MIT |
| The method, and some small functions | VLFeat, as it is in COLMAP | BSD-2-Clause |

The license texts are in the patch, in `src/thirdparty/cusift`, and are copied
into the `licenses` folder of the build.

## What was changed

`patches/colmap-4.1.1-cusift.patch` holds all of it. The pull request was written
for a later COLMAP (`137f21680c79d3f2fffbb1d11deb367162aa6f83`). To fit 4.1.1:

- everything about the feature types 4.1.1 does not have (LoMa, FlexGlue) is left out;
- the automatic reconstructor, the window program and Python do not know cusift;
- the tests are left out, since they need the later COLMAP. The README of cusift
  still names them.

The files in `src/thirdparty/cusift` are unchanged.

## How to use it

    colmap feature_extractor --FeatureExtraction.type CUSIFT --FeatureExtraction.use_gpu 1 ...
    colmap sequential_matcher --FeatureMatching.type CUSIFT_GEMM --FeatureMatching.use_gpu 1 ...

Always say `use_gpu`: without SiftGPU it is off by default, for finding and for
matching. It needs an NVIDIA card. Without one, use the types `SIFT` and `SIFT_BRUTEFORCE`
with `use_gpu 0`: they work on the processor. The features are ordinary SIFT
features, so both ways can read each other's database.

## The other changes to COLMAP

`cmake/patch_colmap_clean.cmake` takes out SiftGPU and CHOLMOD; its first lines
say how. It also lets matching use the graphics card without SiftGPU. CGAL and
LSD are switched off in `CMakeLists.txt`, and so is ONNX Runtime: the learned
features and matchers (ALIKED, LightGlue) are not in this build.
