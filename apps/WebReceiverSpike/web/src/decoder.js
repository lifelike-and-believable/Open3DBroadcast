// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// A thin JS wrapper over the wasm build of the Open3DBroadcast core
// (core/decoder_wasm.cpp). One Decoder per sender stream.

export class Decoder {
	constructor(module) {
		this.m = module;
		this.handle = module._o3ds_dec_create();
		this.cap = 0;
		this.buf = 0;
		this.countPtr = module._malloc(4);
	}

	/** Parses one mocap frame. Returns true when it was applied. */
	parse(bytes) {
		const m = this.m;
		if (bytes.length > this.cap) {
			if (this.buf) m._free(this.buf);
			this.cap = Math.max(bytes.length, 4096);
			this.buf = m._malloc(this.cap);
		}
		m.HEAPU8.set(bytes, this.buf);
		return m._o3ds_dec_parse(this.handle, this.buf, bytes.length) === 1;
	}

	status() {
		return JSON.parse(this.m.UTF8ToString(this.m._o3ds_dec_status_json(this.handle)));
	}

	subjectCount() {
		return this.m._o3ds_dec_subject_count(this.handle);
	}


	/** World joint positions of subject `index`, x y z per joint (a copy). */
	positions(index = 0) {
		const ptr = this.m._o3ds_dec_positions(this.handle, index, this.countPtr);
		const count = this.m.HEAP32[this.countPtr >> 2];
		return new Float32Array(this.m.HEAPF32.buffer, ptr, count * 3).slice();
	}

	parents(index = 0) {
		const ptr = this.m._o3ds_dec_parents(this.handle, index, this.countPtr);
		const count = this.m.HEAP32[this.countPtr >> 2];
		return new Int32Array(this.m.HEAP32.buffer, ptr, count).slice();
	}

	curves(index = 0) {
		const ptr = this.m._o3ds_dec_curves(this.handle, index, this.countPtr);
		const count = this.m.HEAP32[this.countPtr >> 2];
		return new Float32Array(this.m.HEAPF32.buffer, ptr, count).slice();
	}
}
