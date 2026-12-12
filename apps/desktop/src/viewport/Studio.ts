import * as THREE from "three";
import { RoomEnvironment } from "three/examples/jsm/environments/RoomEnvironment.js";

/** Presentation only. Neither the grid nor the shadow catcher belongs to the pick scene. */
export class Studio {
  readonly grid = new THREE.GridHelper(1600, 80, 0xa4b5cb, 0xbfcddd);
  private readonly floor = new THREE.Mesh(
    new THREE.PlaneGeometry(1, 1),
    new THREE.ShadowMaterial({ color: 0x344660, opacity: 0.16, depthWrite: false })
  );
  private readonly key = new THREE.DirectionalLight(0xfffaf2, 2.1);
  private readonly lighting: THREE.WebGLRenderTarget;

  constructor(scene: THREE.Scene, renderer: THREE.WebGLRenderer) {
    const room = new RoomEnvironment();
    const pmrem = new THREE.PMREMGenerator(renderer);
    this.lighting = pmrem.fromScene(room, 0.04);
    scene.environment = this.lighting.texture;
    scene.environmentIntensity = 0.92;
    room.dispose();
    pmrem.dispose();

    const fill = new THREE.HemisphereLight(0xeaf3ff, 0xb3bdca, 1.2);
    fill.position.set(0, 0, 1);
    const rim = new THREE.DirectionalLight(0xc5deff, 1.45);
    rim.position.set(2, 3, 2);
    renderer.shadowMap.enabled = true;
    renderer.shadowMap.type = THREE.PCFShadowMap;
    renderer.shadowMap.autoUpdate = false;
    this.key.castShadow = true;
    this.key.shadow.mapSize.set(1024, 1024);
    this.key.shadow.radius = 6;
    this.key.shadow.bias = -0.00035;
    this.floor.receiveShadow = true;
    this.grid.rotation.x = Math.PI / 2;
    this.grid.material.transparent = true;
    this.grid.material.depthWrite = false;
    this.grid.material.opacity = 0.46;
    // Fade the outer grid cells so the edge of the helper never reads as a model boundary.
    this.grid.material.onBeforeCompile = shader => {
      shader.vertexShader = "varying vec2 gridCoord;\n" + shader.vertexShader
        .replace("#include <begin_vertex>", "#include <begin_vertex>\ngridCoord = position.xz;");
      shader.fragmentShader = "varying vec2 gridCoord;\n" + shader.fragmentShader
        .replace("#include <opaque_fragment>",
          "diffuseColor.a *= 1.0 - smoothstep(180., 790., length(gridCoord));\n#include <opaque_fragment>");
    };
    scene.add(fill, this.key, this.key.target, rim, this.floor, this.grid);
  }

  fit(bounds: THREE.Box3): void {
    if (bounds.isEmpty()) return;
    const center = bounds.getCenter(new THREE.Vector3());
    const radius = Math.max(bounds.getSize(new THREE.Vector3()).length() * 0.65, 1);
    this.floor.position.set(center.x, center.y, bounds.min.z - radius * 0.0005);
    this.floor.scale.setScalar(radius * 6);
    this.grid.position.z = bounds.min.z - radius * 0.001;
    const scale = 10 ** Math.round(Math.log10(radius / 200));
    this.grid.scale.setScalar(scale);
    this.grid.position.x = Math.round(center.x / (20 * scale)) * 20 * scale;
    this.grid.position.y = Math.round(center.y / (20 * scale)) * 20 * scale;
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
    this.grid.dispose();
    this.floor.material.dispose();
    this.floor.geometry.dispose();
  }
}
