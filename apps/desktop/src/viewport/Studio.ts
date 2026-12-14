import * as THREE from "three";
import { RoomEnvironment } from "three/examples/jsm/environments/RoomEnvironment.js";

/** Presentation only. Neither the grid nor the shadow catcher belongs to the pick scene. */
export class Studio {
  // Screen-space antialiasing keeps the dots fine across orthogonal and oblique views.
  // Fade below a few pixels per cell to prevent moiré when zoomed out.
  readonly grid = new THREE.Mesh(
    new THREE.PlaneGeometry(1, 1),
    new THREE.ShaderMaterial({
      transparent: true,
      depthWrite: false,
      vertexShader: `
        varying vec2 cells;
        void main() {
          cells = position.xy * 92.0;
          gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.);
        }
      `,
      fragmentShader: `
        varying vec2 cells;
        void main() {
          vec2 width = max(fwidth(cells), vec2(.00001));
          vec2 delta = abs(fract(cells + 0.5) - 0.5) / width;
          float opacity = 1. - smoothstep(.35, 1.12, length(delta));
          opacity *= 1. - smoothstep(17., 45., length(cells));
          opacity *= 1. - smoothstep(.075, .2, max(width.x, width.y));
          gl_FragColor = vec4(.26, .38, .44, opacity * .22);
        }
      `,
    })
  );
  private readonly floor = new THREE.Mesh(
    new THREE.PlaneGeometry(1, 1),
    new THREE.ShadowMaterial({ color: 0x283941, opacity: 0.2, depthWrite: false })
  );
  private readonly key = new THREE.DirectionalLight(0xfffaf2, 2.1);
  private readonly lighting: THREE.WebGLRenderTarget;

  constructor(scene: THREE.Scene, renderer: THREE.WebGLRenderer) {
    const room = new RoomEnvironment();
    const pmrem = new THREE.PMREMGenerator(renderer);
    this.lighting = pmrem.fromScene(room, 0.04);
    scene.environment = this.lighting.texture;
    scene.environmentIntensity = 0.64;
    room.dispose();
    pmrem.dispose();

    const fill = new THREE.HemisphereLight(0xf1f6ff, 0xafbdca, 1.6);
    fill.position.set(0, 0, 1);
    const rim = new THREE.DirectionalLight(0xd0e9ff, 1.1);
    rim.position.set(1, 0.8, 0.4);
    renderer.shadowMap.enabled = true;
    const soft = renderer.extensions.has("EXT_color_buffer_float");
    renderer.shadowMap.type = soft ? THREE.VSMShadowMap : THREE.PCFShadowMap;
    renderer.shadowMap.autoUpdate = false;
    this.key.castShadow = true;
    this.key.shadow.mapSize.set(1024, 1024);
    this.key.shadow.radius = soft ? 8 : 4;
    this.key.shadow.blurSamples = 8;
    this.key.shadow.bias = -0.00032;
    this.floor.receiveShadow = true;
    scene.add(fill, this.key, this.key.target, rim, this.floor, this.grid);
  }

  fit(bounds: THREE.Box3): void {
    if (bounds.isEmpty()) return;
    const center = bounds.getCenter(new THREE.Vector3());
    const radius = Math.max(bounds.getSize(new THREE.Vector3()).length() * 0.65, 1);
    this.floor.position.set(center.x, center.y, bounds.min.z - radius * 0.0005);
    this.floor.scale.setScalar(radius * 6);
    // Keep the grid aligned to the origin even as the local frame changes.
    const spacing = 2 ** Math.round(Math.log2(radius / 16));
    this.grid.scale.setScalar(92 * spacing);
    this.grid.position.set(
      Math.round(center.x / spacing) * spacing,
      Math.round(center.y / spacing) * spacing,
      bounds.min.z - radius * 0.001,
    );
    this.key.shadow.normalBias = radius * 0.0008;
    this.key.target.position.copy(center);
    this.key.position.copy(center).addScaledVector(new THREE.Vector3(-1.1, -1.4, 3), radius);
    const camera = this.key.shadow.camera;
    Object.assign(camera, { top: radius, bottom: -radius, left: -radius, right: radius,
      near: radius * 0.1, far: radius * 6 });
    camera.updateProjectionMatrix();
  }

  dispose() {
    this.lighting.dispose();
    this.key.shadow.dispose();
    this.grid.geometry.dispose();
    this.grid.material.dispose();
    this.floor.material.dispose();
    this.floor.geometry.dispose();
  }
}
