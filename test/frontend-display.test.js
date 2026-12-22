const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');

test('parent displays latest corrected attendance',()=>{
  const source=fs.readFileSync('public/parent.js','utf8');
  const start=source.indexOf('function effectiveStatus(');
  const end=source.indexOf('function statusLabel(',start);
  const context={attendance:[{attendance_id:'a',lesson_id:'l',lesson_date:'2026-01-01',status:'ABSENT'}],
    corrections:[{attendance_id:'a',corrected_status:'PRESENT'}]};
  vm.runInNewContext(source.slice(start,end),context);
  assert.equal(context.statusFor({lesson_id:'l'},'2026-01-01'),'PRESENT');
  assert.equal(context.statusFor({lesson_id:'other'},'2026-01-01'),'NOT_RECORDED');
});

test('teacher roster applies latest correction without changing original records',async()=>{
  const source=fs.readFileSync('public/enseignant.js','utf8');
  const start=source.indexOf('async function withCorrections(');
  const end=source.indexOf('\n}',start)+2;
  const context={rows:async()=>[
    {attendance_id:'a',corrected_status:'PRESENT'},
    {attendance_id:'a',corrected_status:'ABSENT'}
  ],db:{from:()=>({select:()=>({in:()=>({order:()=>({})})})})}};
  vm.runInNewContext(source.slice(start,end),context);
  const input=[{attendance_id:'a',status:'ABSENT'},{attendance_id:'b',status:'ABSENT'}];
  const result=await context.withCorrections(input);
  assert.equal(result[0].status,'PRESENT');
  assert.equal(result[1].status,'ABSENT');
  assert.equal(input[0].status,'ABSENT');
});
