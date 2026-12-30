'use strict';
(() => {
  const config=window.SMART_SCHOOL_TEST_CONFIG;
  window.smartSchoolPath=(path='')=>`/${String(path).replace(/^\/+/, '')}`;
  const blocked='dnkaxkxncgnrgijrmstx';
  const validUrl=typeof config?.url==='string' && /^https:\/\/[a-z0-9-]+\.supabase\.co$/i.test(config.url);
  if(config?.environment!=='TEST'||!validUrl||config.url.toLowerCase().includes(blocked)||!config?.publishableKey||!window.supabase?.createClient){window.smartSchoolSupabase=null;window.smartSchoolTestConfigError='TEST backend configuration is missing or rejected. Production fallback is disabled.';return;}
  window.smartSchoolSupabase=window.supabase.createClient(config.url,config.publishableKey,{auth:{autoRefreshToken:true,persistSession:true,detectSessionInUrl:false}});
  window.smartSchoolLoginEmail=loginId=>`id-${Array.from(new TextEncoder().encode(String(loginId).trim()),b=>b.toString(16).padStart(2,'0')).join('')}@login.smart-school-test.invalid`;
})();
