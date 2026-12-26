# 3D Gaussian Splatting

## What This Test Covers
Validates `GaussianSplatPass`, including 3D-to-2D covariance projection, spherical harmonics (SH0) color evaluation, GPU depth sorting of splat primitives, instanced quad expansion, and back-to-front premultiplied alpha compositing.

## Use Case
3D Gaussian Splatting (3DGS) renders real-time photorealistic radiance fields captured from multi-view imagery or scans by representing scenes as oriented anisotropic 3D Gaussian ellipsoids sorted and alpha-blended in screen space.

## Test Design
- **36 spiraled anisotropic ellipsoids**: Arranged along a 3D helix with varying non-uniform scales, quaternion rotations, depths, and rainbow SH0 colors to test 3D covariance projection, screen-space ellipse orientation, and perspective scaling.
- **3 overlapping central translucent ellipsoids**: Placed at distinct depths (`z = -0.6` blue back, `z = 0.0` red middle, `z = +0.6` green front) with semi-transparent opacities (`0.65–0.85`).
- **Why this isolates 3DGS correctness**: Overlapping translucent splats at known depths immediately expose incorrect sort keys, wrong sort order (front-to-back vs back-to-front), or broken alpha blending, while non-uniform rotations expose Jacobian/covariance projection bugs.

## Expected Result
- A smooth rainbow spiral of soft, rotated elliptical splats receding into depth.
- In the center, the green front ellipsoid cleanly blends over the red middle ellipsoid, which blends over the blue back ellipsoid, with smooth Gaussian falloff and no hard quad clipping edges.

## Reference
![Reference](reference.png "Reference")
