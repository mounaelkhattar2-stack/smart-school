import { createClient } from 'https://esm.sh/@supabase/supabase-js@2';
import bcrypt from 'npm:bcryptjs@3.0.2';
const url = Deno.env.get('SUPABASE_URL') || '';
const testMode = Deno.env.get('SMART_SCHOOL_TEST_MODE') === 'true';
if (!testMode || url.includes('dnkaxkxncgnrgijrmstx') || url.includes('mounaelkhattar2-stack')) throw new Error('TEST-only backend configuration required.');
const serviceKey=Deno.env.get('SUPABASE_SERVICE_ROLE_KEY')||'';
if(!url||!serviceKey)throw new Error('Required Edge Function secrets are missing.');
const cors={'Access-Control-Allow-Origin':(Deno.env.get('SMART_SCHOOL_TEST_ALLOWED_ORIGIN') || 'http://127.0.0.1:5173'),'Access-Control-Allow-Headers':'authorization, apikey, content-type, x-client-info','Access-Control-Allow-Methods':'POST, OPTIONS','Vary':'Origin'};
const reply=(status,body)=>new Response(JSON.stringify(body),{status,headers:{...cors,'Content-Type':'application/json','Cache-Control':'no-store'}});
const generic={message:'Votre demande a été transmise. La Direction doit la vérifier avant toute création de compte.'};
const MAX_REQUEST_BYTES=16*1024;
class RequestBodyTooLarge extends Error {}
async function readBoundedJsonObject(req:Request):Promise<Record<string,unknown>>{
 const contentLength=req.headers.get('content-length');
 if(contentLength&&/^\d+$/.test(contentLength)&&Number(contentLength)>MAX_REQUEST_BYTES)throw new RequestBodyTooLarge();
 if(!req.body)throw new Error('Missing request body');
 const reader=req.body.getReader(),chunks:Uint8Array[]=[];let total=0;
 try{
  while(true){
   const {done,value}=await reader.read();
   if(done)break;
   total+=value.byteLength;
   if(total>MAX_REQUEST_BYTES){await reader.cancel().catch(()=>{});throw new RequestBodyTooLarge();}
   chunks.push(value);
  }
 }finally{reader.releaseLock();}
 const bytes=new Uint8Array(total);let offset=0;
 for(const chunk of chunks){bytes.set(chunk,offset);offset+=chunk.byteLength;}
 const parsed:unknown=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes));
 if(parsed===null||typeof parsed!=='object'||Array.isArray(parsed))throw new Error('JSON body must be an object');
 return parsed as Record<string,unknown>;
}
Deno.serve(async req=>{
 if(req.method==='OPTIONS')return new Response('ok',{headers:cors});
 if(req.method!=='POST')return reply(405,{error:'Méthode non autorisée.'});
 let input:Record<string,unknown>;
 try{input=await readBoundedJsonObject(req);}catch(error){
  if(error instanceof RequestBodyTooLarge)return reply(413,{error:'La demande est trop volumineuse.'});
  return reply(400,{error:'Formulaire invalide.'});
 }
 const stringFields=['parent_name','child_name','class_id','massar_id','email','phone','password','password_confirmation'];
 if(stringFields.some(field=>typeof input[field]!=='string')||input.confirmed!==true)return reply(400,{error:'Vérifiez les champs et la confirmation du mot de passe.'});
 const rawClassNumber=input.class_number;
 const classNumber=typeof rawClassNumber==='number'&&Number.isInteger(rawClassNumber)?rawClassNumber:
  typeof rawClassNumber==='string'&&/^\d+$/.test(rawClassNumber.trim())?Number(rawClassNumber.trim()):NaN;
 const parentName=(input.parent_name as string).trim(),childName=(input.child_name as string).trim(),classId=(input.class_id as string).trim().toUpperCase(),massar=(input.massar_id as string).trim().toUpperCase(),email=(input.email as string).trim().toLowerCase(),phone=(input.phone as string).trim(),confirmation=input.password_confirmation as string;let password=input.password as string;
 if(parentName.length<3||parentName.length>120||childName.length<3||childName.length>120||!/^[A-Z0-9-]{5,24}$/i.test(massar)||!/^[A-Z0-9_-]{2,20}$/.test(classId)||!Number.isInteger(classNumber)||classNumber<1||classNumber>60||!/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(email)||email.length>160||phone.length<6||phone.length>30||password.length<10||password.length>200||password!==confirmation)return reply(400,{error:'Vérifiez les champs et la confirmation du mot de passe.'});
 const admin=createClient(url,serviceKey,{auth:{persistSession:false,autoRefreshToken:false}});
 try{
  const passwordHash=await bcrypt.hash(password,12),requestId=`INS-${crypto.randomUUID()}`,accountId=`PAR-${crypto.randomUUID()}`;
  const {data,error}=await admin.rpc('service_submit_parent_registration',{p_request_id:requestId,p_parent_id:accountId,p_parent_name:parentName,p_child_name:childName,p_class_id:classId,p_class_number:classNumber,p_massar_id:massar,p_email:email,p_phone:phone,p_password_hash:passwordHash});
  if(error){if(error.code==='P0002'||error.code==='23505'||error.code==='22023')return reply(202,generic);return reply(500,{error:'La demande n’a pas pu être enregistrée. Réessayez plus tard.'});}
  return reply(202,{...generic,account_id:accountId});
 }finally{password='';input.password='';input.password_confirmation='';await admin.auth.signOut({scope:'local'}).catch(()=>{});}
});
