// Regression test for patch 0029: incremental-GC SATB pre-write barriers on
// StoreElementHole (in-bounds overwrite) and inline property-ADD shape
// transitions (AddAndStoreSlot / AllocateAndStoreSlot / EmitPropStoreIC ADD-IC).
//
// Run with GECKO_GCZEAL=4,1 (pre-write barrier verifier) or GECKO_GCZEAL=10,100
// (multi-slice incremental GC). Expected: SEH_PREBAR_BAD=0.
//
// Before patch 0029, StoreElementHole's in-bounds branch overwrote elements[i]
// without EmitGuardedValuePreBarrier: moving the last reference to a tenured
// object from a white array into an already-black container during incremental
// marking let the object be swept (poisoned with 0x4b4b4b4b) while still live.
// A subsequent store of a nursery value into that object entered WJH_POSTBARRIER
// and crashed in TenuringTracer::traceObject reading shape->base().

function writeHole(arr, idx, val) {
  // Mixing appends (idx === arr.length) with in-bounds overwrites makes Warp
  // emit MStoreElementHole rather than MStoreElement.
  arr[idx] = val;
}

function addProps(o, a, b, c, d, e, f, g) {
  // Exercises AddAndStoreSlot (fixed slots) and AllocateAndStoreSlot (dynamic
  // overflow) plus EmitPropStoreIC ADD-IC on repeated shape transitions.
  o.p0 = a;
  o.p1 = b;
  o.p2 = c;
  o.p3 = d;
  o.p4 = e;
  o.p5 = f;
  o.p6 = g;
  return o;
}

function testStoreElementHole() {
  var holder = [];
  var moved = [];
  // Warm writeHole so it compiles with MStoreElementHole (both append & overwrite).
  for (var i = 0; i < 6000; i++) {
    var obj = { id: i, child: null };
    writeHole(holder, i, obj);
  }
  // Tenure everything so objects participate in major incremental GC.
  gc();

  var bad = 0;
  for (var round = 0; round < 12; round++) {
    // Move tenured objects from `holder` into `moved` (already-marked root array)
    // and immediately overwrite the old slot via StoreElementHole in-bounds.
    for (var i = 0; i < holder.length; i++) {
      var o = holder[i];
      writeHole(moved, i, o);
      writeHole(holder, i, null);
      // Store a fresh nursery object into the moved tenured object so a swept
      // object is immediately buffered in WholeCellBuffer and touched by the
      // next minor GC's TenuringTracer::traceObject.
      o.child = { tag: round, idx: i };
    }
    gc();
    // Verify every moved tenured object is still intact and move them back.
    for (var i = 0; i < moved.length; i++) {
      var o = moved[i];
      if (!o || o.id !== i || !o.child || o.child.tag !== round || o.child.idx !== i) {
        bad++;
      }
      writeHole(holder, i, o);
      writeHole(moved, i, null);
    }
  }
  return bad;
}

function testAddShapePreBarrier() {
  var keep = [];
  for (var i = 0; i < 4000; i++) {
    keep.push({});
  }
  gc();
  var bad = 0;
  for (var i = 0; i < keep.length; i++) {
    var o = addProps(keep[i], i, i + 1, i + 2, i + 3, i + 4, i + 5, { v: i });
    if (o.p0 !== i || o.p6.v !== i) bad++;
  }
  gc();
  for (var i = 0; i < keep.length; i++) {
    if (keep[i].p0 !== i || keep[i].p6.v !== i) bad++;
  }
  return bad;
}

var bad = testStoreElementHole() + testAddShapePreBarrier();
print("SEH_PREBAR_BAD=" + bad);
