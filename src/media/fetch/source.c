// SPDX-License-Identifier: Apache-2.0
#include "source.h"
#include "bytes.h"
#include <openssl/md5.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
mediastatus weberror(mediastatus stop, webrc rc) { return stop != mediaok ? stop : rc == wctimeout ? timedout : rc == wcnomem ? nomemory : nonetwork; }
webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check, int64_t wait) {
 for(unsigned hops = 0; hops < 6; ++hops) {
  const int64_t now = mono_ms();
  const webrc rc = webask(conn, &(webreq){.url = url, .method = "GET", .fields = fields}, check, now + 3000, now + wait);
  if(rc != wcheaders || (*conn)->head.status / 100 != 3 || !urlredirect(url, httpfind(&(*conn)->head, "Location"))) return rc;
 }
 return wcheaders;
}
static bool stopped(const void *input) { return iocheck(input) != mediaok; }
static mediastatus refused(unsigned status) { return status / 100 != 5 && status != 408 && status != 429 ? noaccess : nonetwork; }
typedef struct websource {
 mediain input;
 webconn *conn;
 weburl *url;
 uint64_t total, first, left;
 strview body;
 httpreply *opening;
} websource;
static const uint8_t *sourcekeep(void *self, size_t *left) {
 websource *s = self;
 const uint64_t at = s->input.position - s->first;
 if(at < s->body.size) {
  *left = s->body.size - at;
  return (const uint8_t *)s->body.data + at;
 }
 if(s->opening && s->input.position < s->opening->size) {
  *left = s->opening->size - s->input.position;
  return s->opening->data + s->input.position;
 }
 return nullptr;
}
static mediastatus pump(websource *s, const webcheck *check) {
 s->first += s->body.size;
 s->body = (strview){};
 const webrc rc = webstep(s->conn, check, mono_ms() + 8000, &s->body);
 if(rc != wcbody) return weberror(iocheck(&s->input), rc);
 s->left -= s->body.size;
 return !s->opening || replyadd(s->opening, s->body) ? mediaok : nomemory;
}
static mediastatus load(websource *s) {
 const webcheck check = {stopped, &s->input};
 const uint64_t first = s->input.position, limit = s->total ? 262144 : 65536;
 if(first - s->first < s->body.size + s->left) return pump(s, &check);
 char fields[512];
 snprintf(fields, sizeof(fields), "Range: bytes=%" PRIu64 "-%" PRIu64 "\r\n%s" webfields, first, first + limit - 1, s->total ? "" : "Icy-MetaData: 1\r\n");
 s->body = (strview){};
 s->left = 0;
 weburl url;
 urlcopy(&url, s->url);
 const webrc rc = webget(&s->conn, &url, fields, &check, 8000);
 weburl *kept = urlkeep(s->url, &url);
 if(!kept) return nomemory;
 s->url = kept;
 if(rc != wcheaders) return weberror(iocheck(&s->input), rc);
 const webhead *head = &s->conn->head;
 const bool part = head->status == 206;
 strview range = httpfind(head, "Content-Range");
 textsplit(&range, '/');
 uint64_t total = head->length;
 if(head->status >= 300) return refused(head->status);
 if(part ? !asciiuint(range.data, range.size, 10, UINT64_MAX, &total) || !total : first || !total || total > 1 << 24) return nosource;
 if(head->icy && !s->total) return nosource;
 replyfree(s->opening);
 s->opening = s->total ? nullptr : calloc(1, sizeof(*s->opening));
 s->total = total;
 s->first = first;
 s->left = head->sized ? head->length : total - first < limit ? total - first : limit;
 return mediaok;
}
static mediastatus sourceread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 websource *s = self;
 for(;;) {
  if(s->total && s->input.position >= s->total) return mediaeof;
  size_t left;
  const uint8_t *data = sourcekeep(s, &left);
  if(data) {
   *read = cap < left ? cap : left;
   memcpy(buffer, data, *read);
   s->input.position += *read;
   return mediaok;
  }
  const mediastatus status = load(s);
  if(status != mediaok) return status;
 }
}
static mediastatus sourcesize(void *self, uint64_t *size) {
 websource *s = self;
 const mediastatus status = s->total ? mediaok : load(s);
 *size = s->total;
 return status;
}
static mediastatus sourceseek(void *self, uint64_t position) {
 websource *s = self;
 uint64_t size;
 const mediastatus status = sourcesize(s, &size);
 if(status == mediaok) s->input.position = position;
 return status;
}
static void sourcefree(void *self) {
 websource *s = self;
 webpark(&s->conn);
 replyfree(s->opening);
 free(s->url);
 free(s);
}
mediastatus openhttp(strview url, mediain **out) {
 static const inops ops = {.read = sourceread, .borrow = sourcekeep, .seek = sourceseek, .size = sourcesize, .destroy = sourcefree};
 websource *s = calloc(1, sizeof(*s));
 if(!s) return nomemory;
 s->input.ops = &ops;
 *out = &s->input;
 s->url = urlnew(url);
 return s->url ? mediaok : nosource;
}
typedef struct webradio {
 mediain input;
 webconn *conn;
 weburl url;
 strview body;
 uint64_t every, audio, skip;
 size_t kept;
 uint8_t replay[16 * 1024];
} webradio;
static mediastatus radioread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 webradio *r = self;
 size_t n;
 if(r->input.position < r->kept) {
  n = r->kept - r->input.position;
  if(n > cap) n = cap;
  memcpy(buffer, r->replay + r->input.position, n);
 } else {
  while(!r->body.size || (r->every && (r->skip || !r->audio))) {
   if(!r->body.size) {
    const webrc rc = webstep(r->conn, &(webcheck){stopped, &r->input}, mono_ms() + 30000, &r->body);
    if(rc == wcdone) return mediaeof;
    if(rc != wcbody) return weberror(iocheck(&r->input), rc);
    continue;
   }
   n = 1;
   if(r->skip) {
    n = r->skip < r->body.size ? r->skip : r->body.size;
    r->skip -= n;
   } else {
    r->skip = (uint8_t)*r->body.data * 16U;
    r->audio = r->every;
   }
   r->body = (strview){r->body.data + n, r->body.size - n};
  }
  n = cap < r->body.size ? cap : r->body.size;
  if(r->every && n > r->audio) n = r->audio;
  if(r->kept < sizeof(r->replay)) {
   if(n > sizeof(r->replay) - r->kept) n = sizeof(r->replay) - r->kept;
   memcpy(r->replay + r->kept, r->body.data, n);
   r->kept += n;
  }
  memcpy(buffer, r->body.data, n);
  if(r->every) r->audio -= n;
  r->body = (strview){r->body.data + n, r->body.size - n};
 }
 r->input.position += n;
 *read = n;
 return mediaok;
}
static mediastatus radioseek(void *self, uint64_t position) {
 webradio *r = self;
 if(position || r->input.position > r->kept) return nosource;
 r->input.position = 0;
 return mediaok;
}
static void radiofree(void *self) {
 webradio *r = self;
 httpfree(r->conn);
 free(r);
}
mediastatus openlive(strview url, stopflag *cancel, int64_t deadline_ns, mediain **out) {
 static const inops ops = {.read = radioread, .seek = radioseek, .destroy = radiofree};
 webradio *r = calloc(1, sizeof(*r));
 if(!r) return nomemory;
 r->input.ops = &ops;
 *out = &r->input;
 r->input.cancel = cancel;
 r->input.deadline_ns = deadline_ns;
 if(!urlparse(url, &r->url)) return nosource;
 const webrc rc = webget(&r->conn, &r->url, "Icy-MetaData: 1\r\n" webfields, &(webcheck){stopped, *out}, 30000);
 if(rc != wcheaders) return weberror(iocheck(*out), rc);
 if(r->conn->head.status != 200) return refused(r->conn->head.status);
 const strview every = httpfind(&r->conn->head, "icy-metaint");
 if(asciiuint(every.data, every.size, 10, SIZE_MAX, &r->every)) r->audio = r->every;
 return mediaok;
}
typedef struct bfkey { uint32_t p[18], s[1024]; } bfkey;
static void bfblock(const bfkey *key, uint32_t *left, uint32_t *right, bool encrypt) {
 uint32_t l = *left, r = *right;
 for(int i = 0; i < 16; ++i) {
  l ^= key->p[encrypt ? i : 17 - i];
  r ^= ((key->s[l >> 24] + key->s[256 + (l >> 16 & 255)]) ^ key->s[512 + (l >> 8 & 255)]) + key->s[768 + (l & 255)];
  l ^= r, r ^= l, l ^= r;
 }
 *left = r ^ key->p[encrypt ? 17 : 0], *right = l ^ key->p[encrypt ? 16 : 1];
}
static void bfdec4(const bfkey *key, uint32_t l[4], uint32_t r[4]) {
 for(int i = 17; i > 1; --i)
  for(int k = 0; k < 4; ++k) {
   l[k] ^= key->p[i];
   r[k] ^= ((key->s[l[k] >> 24] + key->s[256 + (l[k] >> 16 & 255)]) ^ key->s[512 + (l[k] >> 8 & 255)]) + key->s[768 + (l[k] & 255)];
   const uint32_t t = l[k];
   l[k] = r[k], r[k] = t;
  }
 for(int k = 0; k < 4; ++k) {
  const uint32_t t = r[k] ^ key->p[0];
  r[k] = l[k] ^ key->p[1], l[k] = t;
 }
}
static void bfinit(bfkey *key, const uint8_t *data) {
 static const char *const pi[] = {
 "243f6a8885a308d313198a2e03707344a4093822299f31d0082efa98ec4e6c89452821e638d01377be5466cf34e90c6cc0ac29b7c97c50dd3f84d5b5b54709179216d5d98979fb1bd1310ba698dfb5ac2ffd72dbd01adfb7b"
 "8e1afed6a267e96ba7c9045f12c7f9924a19947b3916cf70801f2e2858efc16636920d871574e69a458fea3f4933d7e0d95748f728eb658718bcd5882154aee7b54a41dc25a59b59c30d5392af26013c5d1b023286085f0ca"
 "417918b8db38ef8e79dcb0603a180e6c9e0e8bb01e8a3ed71577c1bd314b2778af2fda55605c60e65525f3aa55ab945748986263e8144055ca396a2aab10b6b4cc5c341141e8cea15486af7c72e993b3ee1411636fbc2a2ba"
 "9c55d741831f6ce5c3e169b87931eafd6ba336c24cf5c7a325381289586773b8f48986b4bb9afc4bfe81b6628219361d809ccfb21a991487cac605dec8032ef845d5de98575b1dc262302eb651b8823893e81d396acc50f6d"
 "6ff383f442392e0b4482a484200469c8f04a9e1f9b5e21c66842f6e96c9a670c9c61abd388f06a51a0d2d8542f68960fa728ab5133a36eef0b6c137a3be4ba3bf0507efb2a98a1f1651d39af017666ca593e82430e888cee8"
 "619456f9fb47d84a5c33b8b5ebee06f75d885c12073401a449f56c16aa64ed3aa62363f77061bfedf72429b023d37d0d724d00a1248db0fead349f1c09b075372c980991b7b25d479d8f6e8def7e3fe501ab6794c3b976ce0"
 "bd04c006bac1a94fb6409f60c45e5c9ec2196a246368fb6faf3e6c53b51339b2eb3b52ec6f6dfc511f9b30952ccc814544af5ebd09bee3d004de334afd660f2807192e4bb3c0cba85745c8740fd20b5f39b9d3fbdb5579c0b"
 "d1a60320ad6a100c6402c7279679f25fefb1fa3cc8ea5e9f8db3222f83c7516dffd616b152f501ec8ad0552ab323db5fafd23876053317b483e00df829e5c57bbca6f8ca01a87562edf1769dbd542a8f6287effc3ac6732c6"
 "8c4f5573695b27b0bbca58c8e1ffa35db8f011a010fa3d98fd2183b84afcb56c2dd1d35b9a53e479b6f84565d28e49bc4bfb9790e1ddf2daa4cb7e3362fb1341cee4c6e8ef20cada36774c01d07e9efe2bf11fb495dbda4da"
 "e909198eaad8e716b93d5a0d08ed1d0afc725e08e3c5b2f8e7594b78ff6e2fbf2122b648888b812900df01c4fad5ea0688fc31cd1cff191b3a8c1ad2f2f2218be0e1777ea752dfe8b021fa1e5a0cc0fb56f74e818acf3d6ce"
 "89e299b4a84fe0fd13e0b77cc43b81d2ada8d9165fa2668095770593cc7314211a1477e6ad206577b5fa86c75442f5fb9d35cfebcdaf0c7b3e89a0d6411bd3ae1e7e4900250e2d2071b35e226800bb57b8e0af2464369bf00"
 "9b91e5563911d59dfa6aa78c14389d95a537f207d5ba202e5b9c5832603766295cfa911c819684e734a41b3472dca7b14a94a1b5100529a532915d60f573fbc9bc6e42b60a47681e6740008ba6fb5571be91ff296ec6b2a0d"
 "d915b6636521e7b9f9b6ff34052ec585566453b02d5da99f8fa108ba47996e85076a4b7a70e9b5b32944db75092ec4192623ad6ea6b049a7df7d9cee60b88fedb266ecaa8c71699a17ff5664526cc2b19ee1193602a575094"
 "c29a0591340e4183a3e3f54989a5b429d656b8fe4d699f73fd6a1d29c07efe830f54d2d38e6f0255dc14cdd20868470eb266382e9c6021ecc5e09686b3f3ebaefc93c9718146b6a70a1687f358452a0e286b79c5305aa5007"
 "373e07841c7fdeae5c8e7d44ec5716f2b8b03ada37f0500c0df01c1f040200b3ffae0cf51a3cb574b225837a58dc0921bdd19113f97ca92ff69432477322f547013ae5e58137c2dadcc8b576349af3dda7a94461460fd0030"
 "eecc8c73ea4751e41e238cd993bea0e2f3280bba1183eb3314e548b384f6db9086f420d03f60a04bf2cb8129024977c795679b072bcaf89afde9a771fd9930810",
 "b38bae12dccf3f2e5512721f2e6b7124501adde69f84cd877a5847187408da17bc9f9abce94b7d8cec7aec3adb851dfa63094366c464c3d2ef1c18473215d908dd433b3724c2ba1612a14d432a65c45150940002133ae4dd7"
 "1dff89e10314e5581ac77d65f11199b043556f1d7a3c76b3c11183b5924a509f28fe6ed97f1fbfa9ebabf2c1e153c6e86e34570eae96fb1860e5e0a5a3e2ab3771fe71c4e3d06fa2965dcb999e71d0f803e89d65266c8252e"
 "4cc9789c10b36ac6150eba94e2ea78a5fc3c531e0a2df4f2f74ea7361d2b3d1939260f19c279605223a708f71312b6ebadfe6eeac31f66e3bc4595a67bc883b17f37d1018cff28c332ddefbe6c5aa56558218568ab9802eec"
 "ea50fdb2f953b2aef7dad5b6e2f841521b62829076170ecdd4775619f151013cca830eb61bd960334fe1eaa0363cfb5735c904c70a239d59e9e0bcbaade14eecc86bc60622ca79cab5cabb2f3846e648b1eaf19bdf0caa023"
 "69b9655abb5040685a323c2ab4b3319ee9d5c021b8f79b540b19875fa09995f7997e623d7da8f837889a97e32d7711ed935f166812810e358829c7e61fd696dedfa17858ba9957f584a51b2272639b83c3ff1ac24696cdb30"
 "aeb532e30548fd948e46dbc312858ebf2ef34c6ffeafe28ed61ee7c3c735d4a14d9e864b7e342105d14203e13e045eee2b6a3aaabeadb6c4f15facb4fd0c742f442ef6abbb5654f3b1d41cd2105d81e799e86854dc7e44b47"
 "6a3d816250cf62a1f25b8d2646fc8883a0c1c7b6a37f1524c369cb749247848a0b5692b285095bbf00ad19489d1462b17423820e0058428d2a0c55f5ea1dadf43e233f70613372f0928d937e41d65fecf16c223bdb7cde375"
 "9cbee74604085f2a7ce77326ea607808419f8509ee8efd85561d99735a969a7aac50c06c25a04abfc800bcadc9e447a2ec3453484fdd567050e1e9ec9db73dbd3105588cd675fda79e3674340c5c43465713e38d83d28f89e"
 "f16dff20153e21e78fb03d4ae6e39f2bdb83adf7e93d5a68948140f7f64c261c94692934411520f77602d4f7bcf46b2ed4a20068d40824713320f46a43b7d4b7500061af1e39f62e9724454614214f74bf8b88404d95fc1d9"
 "6b591af70f4ddd366a02f45bfbc09ec03bd97857fac6dd031cb850496eb27b355fd3941da2547e6abca0a9a28507825530429f40a2c86dae9b66dfb68dc1462d7486900680ec0a427a18dee4f3ffea2e887ad8cb58ce0067a"
 "f4d6b6aace1e7cd3375fecce78a399406b2a4220fe9e35d9f385b9ee39d7ab3b124e8b1dc9faf74b6d185626a36631eae397b23a6efa74dd5b43326841e7f7ca7820fbfb0af54ed8feb397454056acba48952755533a3a208"
 "38d87fe6ba9b7d096954b55a867bca1159a58cca9296399e1db33a62a4a563f3125f95ef47e1c9029317cfdf8e80204272f7080bb155c05282ce395c11548e4c66d2248c1133fc70f86dc07f9c9ee41041f0f404779a45d88"
 "6e17325f51ebd59bc0d1f2bcc18f41113564257b7834602a9c60dff8e8a31f636c1b0e12b4c202e1329eaf664fd1cad181156b2395e0333e92e13b240b62eebeb92285b2a20ee6ba0d99de720c8c2da2f728d012784595b79"
 "4fd647d0862e7ccf5f05449a36f877d48fac39dfd27f33e8d1e0a476341992eff743a6f6eabf4f8fd37a812dc60a1ebddf8991be14cdb6e6b0dc67b55106d672c372765d43bdcd0e804f1290dc7cc00ffa3b5390f92690fed"
 "0b667b9ffbcedb7d9ca091cf0bd9155ea3bb132f88515bad247b9479bf763bd6eb37392eb3cc1159798026e297f42e312d6842ada7c66a2b3b12754ccc782ef11c6a124237b79251e706a1bbe64bfb63501a6b101811caedf"
 "a3d25bdd8e2e1c3c9444216590a121386d90cec6ed5abea2a64af674eda86a85fbebfe98864e4c3fe9dbc8057f0f7c08660787bf86003604dd1fd8346f6381fb0",
 "7745ae04d736fccc83426b33f01eab71b08041873c005e5f77a057bebde8ae2455464299bf582e614e58f48ff2ddfda2f474ef388789bdc25366f9c3c8b38e74b475f25546fcd9b97aeb26618b1ddf84846a0e79915f95e24"
 "66e598e20b457708cd55591c902de4cb90bace1bb8205d011a862487574a99eb77f19b6e0a9dc09662d09a1c4324633e85a1f0209f0be8c4a99a0251d6efe101ab93d1d0ba5a4dfa186f20f2868f169dcb7da83573906fea1"
 "e2ce9b4fcd7f5250115e01a70683faa002b5c40de6d0279af88c27773f8641c3604c0661a806b5f0177a28c0f586e0006058aa30dc7d6211e69ed72338ea6353c2dd94c2c21634bbcbee5690bcb6deebfc7da1ce591d766f0"
 "5e4094b7c018839720a3d7c927c2486e3725f724d9db91ac15bb4d39eb8fced54557808fca5b5d83d7cd34dad0fc41e50ef5eb161e6f8a28514d96c51133c6fd5c7e756e14ec4362abfceddc6c837d79a323492638212670e"
 "fa8e406000e03a39ce37d3faf5cfabc277375ac52d1b5cb0679e4fa33742d382274099bc9bbed5118e9dbf0f7315d62d1c7ec700c47bb78c1b6b21a19045b26eb1be6a366eb45748ab2fbc946e79c6a376d26549c2c8530ff"
 "8ee468dde7dd5730a1d4cd04dc62939bbdba9ba4650ac9526e8be5ee304a1fad5f06a2d519a63ef8ce29a86ee22c089c2b843242ef6a51e03aa9cf2d0a483c061ba9be96a4d8fe51550ba645bd62826a2f9a73a3ae14ba995"
 "86ef5562e9c72fefd3f752f7da3f046f6977fa0a5980e4a91587b086019b09e6ad3b3ee593e990fd5a9e34d7972cf0b7d9022b8b5196d5ac3a017da67dd1cf3ed67c7d2d281f9f25cfadf2b89b5ad6b4725a88f54ce029ac7"
 "1e019a5e647b0acfded93fa9be8d3c48d283b57ccf8d5662979132e28785f0191ed756055f7960e44e3d35e8c15056dd488f46dba03a161250564f0bdc3eb9e153c9057a297271aeca93a072a1b3f6d9b1e6321f5f59c66fb"
 "26dcf3197533d928b155fdf5035634828aba3cbb28517711c20ad9f8abcc5167ccad925f4de817513830dc8e379d58629320f991ea7a90c2fb3e7bce5121ce64774fbe32a8b6e37ec3293d4648de53696413e680a2ae0810d"
 "d6db22469852dfd09072166b39a460a6445c0dd586cdecf1c20c8ae5bbef7dd1b588d40ccd2017f6bb4e3bbdda26a7e3a59ff453e350a44bcb4cdd572eacea8fa6484bb8d6612aebf3c6f47d29be463542f5d9eaec2771bf6"
 "4e6370740e0d8de75b1357f8721671af537d5d4040cb084eb4e2cc34d2466a0115af84e1b0042895983a1d06b89fb4ce6ea0486f3f3b823520ab82011a1d4b277227f8611560b1e7933fdcbb3a792b344525bda08839e151c"
 "e794b2f32c9b7a01fbac9e01cc87ebcc7d1f6cf0111c3a1e8aac71a908749d44fbd9ad0dadecbd50ada380339c32ac69136678df9317ce0b12b4ff79e59b743f5bb3af2d519ff27d9459cbf97222c15e6fc2a0f91fc719b94"
 "1525fae59361ceb69cebc2a8645912baa8d1b6c1075ee3056a0c10d25065cb03a442e0ec6e0e1698db3b4c98a0be3278e9649f1f9532e0d392dfd3a0342b8971f21e1b0a74414ba3348cc5be7120c37632d8df359f8d9b992"
 "f2ee60b6f470fe3f11de54cda541edad891ce6279cfcd3e7e6f1618b166fd2c1d05848fd2c5f6fb2299f523f357a632762393a8353156cccd02acf081625a75ebb56e16369788d273ccde96629281b949d04c50901b71c656"
 "14e6c6c7bd327a140a45e1d006c3f27b9ac9aa53fd62a80f00bb25bfe235bdd2f671126905b2040222b6cbcf7ccd769c2b53113ec01640e3d338abbd602547adf0ba38209cf746ce7677afa1c52075606085cbfe4e8ae88dd"
 "87aaaf9b04cf9aa7e1948c25c02fb8a8c01c36ae4d6ebe1f990d4f869a65cdea03f09252dc208e69fb74e6132ce77e25b578fdfe33ac372e6"};
 const char *p = pi[0];
 for(size_t i = 0; i < 1042; ++i) {
  if(i == 348 || i == 696) p = pi[i / 348];
  uint32_t word = 0;
  for(size_t j = 0; j < 8; ++j) word = word << 4 | (uint32_t)((*p & 15) + (*p > '9' ? 9 : 0)), ++p;
  ((uint32_t *)key)[i] = word;
 }
 for(size_t i = 0; i < 18; ++i) key->p[i] ^= readbe32(data + i * 4 % 16);
 uint32_t l = 0, r = 0;
 for(size_t i = 0; i < 1042; i += 2) bfblock(key, &l, &r, true), ((uint32_t *)key)[i] = l, ((uint32_t *)key)[i + 1] = r;
}
typedef struct stripe {
 mediain input;
 mediain *inner;
 bfkey key;
 uint64_t chunk;
 size_t have;
 uint8_t data[6144];
} stripe;
static mediastatus stripefill(stripe *s) {
 const uint64_t at = s->input.position / 6144;
 if(s->have && at == s->chunk) return mediaok;
 mediastatus status = (s->inner->cancel = s->input.cancel, s->inner->deadline_ns = s->input.deadline_ns, s->have = 0, s->inner->ops->seek(s->inner, at * 6144));
 for(size_t read; status == mediaok && s->have < sizeof(s->data); s->have += status == mediaok ? read : 0)
  status = s->inner->ops->read(s->inner, s->data + s->have, sizeof(s->data) - s->have, &read);
 if(status != mediaok && !(status == mediaeof && s->have)) return status;
 if((s->chunk = at, s->have >= 2048))
  for(uint32_t off = 0, ivl = 0x00010203, ivr = 0x04050607; off < 2048; off += 32) {
   uint32_t l[4], r[4], cipherl[4], cipherr[4];
   for(int k = 0; k < 4; ++k) cipherl[k] = l[k] = readbe32(s->data + off + 8 * k), cipherr[k] = r[k] = readbe32(s->data + off + 8 * k + 4);
   bfdec4(&s->key, l, r);
   for(int k = 0; k < 4; ++k) writebe32(s->data + off + 8 * k, l[k] ^ ivl), writebe32(s->data + off + 8 * k + 4, r[k] ^ ivr), ivl = cipherl[k], ivr = cipherr[k];
  }
 return mediaok;
}
static mediastatus striperead(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 stripe *s = self;
 *read = 0;
 while(*read < cap) {
  const mediastatus status = stripefill(s);
  if(status != mediaok) return *read ? mediaok : status;
  const size_t at = (size_t)(s->input.position % 6144), left = s->have > at ? s->have - at : 0, n = cap - *read < left ? cap - *read : left;
  if(!left) return *read ? mediaok : mediaeof;
  memcpy(buffer + *read, s->data + at, n), s->input.position += n, *read += n;
 }
 return mediaok;
}
static mediastatus stripeseek(void *self, uint64_t position) { return ((stripe *)self)->input.position = position, mediaok; }
static mediastatus stripesize(void *self, uint64_t *size) {
 stripe *s = self;
 return s->inner->cancel = s->input.cancel, s->inner->deadline_ns = s->input.deadline_ns, s->inner->ops->size(s->inner, size);
}
static void stripefree(void *self) { inputfree(((stripe *)self)->inner), free(self); }
mediastatus wrapstripe(mediain **io, strview id, const char *master) {
 static const inops ops = {.read = striperead, .seek = stripeseek, .size = stripesize, .destroy = stripefree};
 stripe *s = calloc(1, sizeof(*s));
 if(!s) return nomemory;
 uint8_t digest[16], key[16];
 MD5((const uint8_t *)id.data, id.size, digest);
 for(size_t i = 0; i < 16; ++i)
  key[i] = (uint8_t)("0123456789abcdef"[digest[i / 2] >> (i % 2 ? 0 : 4) & 15] ^ "0123456789abcdef"[digest[8 + i / 2] >> (i % 2 ? 0 : 4) & 15] ^ master[i]);
 return bfinit(&s->key, key), s->input.ops = &ops, s->input.cancel = (*io)->cancel, s->input.deadline_ns = (*io)->deadline_ns, s->inner = *io, *io = &s->input, mediaok;
}
