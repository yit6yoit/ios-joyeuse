/* SPDX-License-Identifier: MIT
 * What a function takes, in words an application can ask for: names, places, types and the layout of its structs, as
 * JSON text for the Metal side (SweetNativeReflection.inc). All of it comes from the metadata the Metal compiler
 * leaves in every module. Included at the end of air_to_nir.c, whose metadata helpers it uses. */

struct jw { char *s; size_t n, cap; bool first; };

static void
jw_raw(struct jw *j, const char *s, size_t n)
{
   if (j->n + n + 1 > j->cap) {
      const size_t cap = MAX2(j->cap * 2, j->n + n + 256);
      char *t = realloc(j->s, cap);
      if (!t)
         return;
      j->s = t;
      j->cap = cap;
   }
   memcpy(j->s + j->n, s, n);
   j->n += n;
   j->s[j->n] = 0;
}

static void
jw_open(struct jw *j, const char *key, char what)
{
   if (!j->first)
      jw_raw(j, ",", 1);
   if (key) {
      jw_raw(j, "\"", 1);
      jw_raw(j, key, strlen(key));
      jw_raw(j, "\":", 2);
   }
   j->first = what != 0;
   if (what)
      jw_raw(j, &what, 1);
}

static void
jw_close(struct jw *j, char what)
{
   jw_raw(j, &what, 1);
   j->first = false;
}

static void
jw_num(struct jw *j, const char *key, uint64_t v)
{
   char b[24];
   jw_open(j, key, 0);
   jw_raw(j, b, snprintf(b, sizeof b, "%" PRIu64, v));
}

static void
jw_str(struct jw *j, const char *key, const char *v)
{
   if (!v)
      return;
   jw_open(j, key, 0);
   jw_raw(j, "\"", 1);
   for (; *v; v++) {
      char b[8];
      if ((unsigned char)*v < 32 || *v == '"' || *v == '\\')
         jw_raw(j, b, snprintf(b, sizeof b, "\\u%04x", (unsigned char)*v));
      else
         jw_raw(j, v, 1);
   }
   jw_raw(j, "\"", 1);
}

/* MTLDataType of a type's name: numbers, vectors and matrices; 0 for what is none of these */
static unsigned
metal_data_type(const char *name)
{
   static const struct { const char *name; uint8_t scalar, matrix; } base[] = {
      { "float", 3, 7 }, { "half", 16, 20 }, { "int", 29, 0 }, { "uint", 33, 0 }, { "short", 37, 0 },
      { "ushort", 41, 0 }, { "char", 45, 0 }, { "uchar", 49, 0 }, { "bool", 53, 0 }, { "long", 81, 0 }, { "ulong", 85, 0 },
   };
   if (!name)
      return 0;
   if (!strncmp(name, "metal::", 7))
      name += 7;
   if (!strncmp(name, "packed_", 7))
      name += 7;
   if (!strcmp(name, "atomic_int") || !strcmp(name, "atomic_uint"))
      return name[7] == 'u' ? 33 : 29;
   size_t n = 0;
   while (name[n] >= 'a' && name[n] <= 'z')
      n++;
   for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
      if (strlen(base[i].name) != n || strncmp(base[i].name, name, n))
         continue;
      const char *r = name + n;
      if (!r[0])
         return base[i].scalar;
      if (r[0] < '2' || r[0] > '4')
         return 0;
      if (!r[1])
         return base[i].scalar + (r[0] - '1');
      if (r[1] == 'x' && r[2] >= '2' && r[2] <= '4' && !r[3] && base[i].matrix)
         return base[i].matrix + (r[0] - '2') * 3 + (r[2] - '2');
      return 0;
   }
   return 0;
}

/* "texture2d_array<half, sample>", also inside "array<..., 8>": MTLTextureType, the type of a texel, depth or not */
static bool
metal_texture_type(const char *name, unsigned *type, unsigned *texel, bool *depth)
{
   static const struct { const char *name; uint8_t type; } kinds[] = {
      { "1d", 0 }, { "1d_array", 1 }, { "2d", 2 }, { "2d_array", 3 }, { "2d_ms", 4 }, { "cube", 5 }, { "cube_array", 6 },
      { "3d", 7 }, { "2d_ms_array", 8 }, { "_buffer", 9 },
   };
   const char *t = name ? strstr(name, "texture") : NULL, *d = name ? strstr(name, "depth") : NULL;
   if (!t && !d)
      return false;
   *depth = !t || (d && d < t);
   const char *k = *depth ? d + 5 : t + 7;
   const size_t n = strcspn(k, "<, ");
   *type = 2;
   for (unsigned i = 0; i < ARRAY_SIZE(kinds); i++)
      if (strlen(kinds[i].name) == n && !strncmp(kinds[i].name, k, n))
         *type = kinds[i].type;
   char el[24] = "";
   if (k[n] == '<')
      snprintf(el, sizeof el, "%.*s", (int)MIN2(strcspn(k + n + 1, ",> "), sizeof el - 1), k + n + 1);
   *texel = metal_data_type(el);
   return true;
}

/* atomic_uint is a struct around its number to the compiler, and that number to everybody else */
static const char *
atomic_inside(const char *type, const struct air_md *sti)
{
   return type && sti && !strncmp(type, "metal::_atomic", 14) && md_str(sti, 3) ? md_str(sti, 3) : NULL;
}

static void reflect_argument(struct jw *j, const struct air_md *d, unsigned depth);

/* five fields a member (byte offset, size of one, how many or 0, type, name), a nested struct's layout before them and
 * what an argument buffer's member stands for after them */
static void
reflect_struct(struct jw *j, const struct air_md *sti, unsigned depth)
{
   jw_open(j, "members", '[');
   for (unsigned i = 0; depth < 12 && i < sti->num_ops;) {
      const struct air_md *nested = NULL, *stands_for = NULL;
      const char *key;
      while ((key = md_str(sti, i)) && !strncmp(key, "air.", 4)) {
         if (!strcmp(key, "air.struct_type_info") && i + 1 < sti->num_ops && sti->ops[i + 1] && sti->ops[i + 1]->kind == AIR_MD_NODE)
            nested = sti->ops[i + 1];
         i += 2;
      }
      uint64_t off, size, count;
      const char *type = md_str(sti, i + 3), *name = md_str(sti, i + 4);
      if (!md_int(sti, i, &off) || !md_int(sti, i + 1, &size) || !md_int(sti, i + 2, &count) || !type)
         break;
      i += 5;
      while ((key = md_str(sti, i)) && !strncmp(key, "air.", 4) && strcmp(key, "air.struct_type_info")) {
         if (!strcmp(key, "air.indirect_argument") && i + 1 < sti->num_ops && sti->ops[i + 1] && sti->ops[i + 1]->kind == AIR_MD_NODE)
            stands_for = sti->ops[i + 1];
         i += 2;
      }
      jw_open(j, NULL, '{');
      jw_str(j, "name", name ? name : "");
      jw_str(j, "type", type);
      jw_num(j, "offset", off);
      jw_num(j, "size", size);
      jw_num(j, "count", count);
      const char *atom = atomic_inside(type, nested);
      jw_num(j, "data", metal_data_type(atom ? atom : type));
      if (nested && !atom)
         reflect_struct(j, nested, depth + 1);
      if (stands_for) {
         jw_open(j, "argument", '{');
         reflect_argument(j, stands_for, depth + 1);
         jw_close(j, '}');
      }
      jw_close(j, '}');
   }
   jw_close(j, ']');
}

static void
reflect_argument(struct jw *j, const struct air_md *d, unsigned depth)
{
   const char *type = md_key_str(d, "air.arg_type_name"), *name = md_key_str(d, "air.arg_name");
   const int at = md_key(d, "air.location_index");
   uint64_t v = 0, index = 0, count = 1;
   if (at >= 0) {
      md_int(d, at + 1, &index);
      md_int(d, at + 2, &count);
   }
   unsigned space = md_key_int(d, "air.address_space", &v) ? v : 0;
   const bool set = md_key(d, "air.indirect_buffer") >= 0, buffer = set || md_key(d, "air.buffer") >= 0;
   jw_str(j, "kind", buffer ? space == 3 ? "threadgroup" : "buffer" : md_key(d, "air.texture") >= 0 ? "texture" :
                     md_key(d, "air.sampler") >= 0 ? "sampler" : md_key(d, "air.indirect_constant") >= 0 ? "constant" : "other");
   jw_str(j, "name", name ? name : "");
   jw_str(j, "type", type);
   jw_num(j, "index", index);
   jw_num(j, "count", count);
   jw_num(j, "access", md_key(d, "air.read_write") >= 0 ? 1 : md_key(d, "air.write") >= 0 ? 2 : 0);
   jw_num(j, "active", md_key(d, "air.arg_unused") < 0);
   jw_num(j, "set", set);
   jw_num(j, "space", space);
   if (md_key_int(d, "air.buffer_size", &v) || md_key_int(d, "air.arg_type_size", &v))
      jw_num(j, "size", v);
   if (md_key_int(d, "air.arg_type_align_size", &v))
      jw_num(j, "align", v);
   unsigned ttype, texel;
   bool is_depth;
   if (md_key(d, "air.texture") >= 0 && metal_texture_type(type, &ttype, &texel, &is_depth)) {
      jw_num(j, "texture", ttype);
      jw_num(j, "texel", texel);
      jw_num(j, "depth", is_depth);
   }
   const struct air_md *sti = md_key_node(d, "air.struct_type_info");
   const char *atom = atomic_inside(type, sti);
   jw_num(j, "data", metal_data_type(atom ? atom : type));
   if (sti && !atom)
      reflect_struct(j, sti, depth);
}

char *
air_reflect(const void *bitcode, size_t size)
{
   void *ctx = ralloc_context(NULL);
   const char *err;
   struct air_module *m = air_module_read(ctx, bitcode, size, &err);
   const struct air_md *entry = NULL;
   if (!m || module_stage(m, &entry) == -2 || !entry) {
      ralloc_free(ctx);
      return NULL;
   }
   struct jw j = { .first = true };
   jw_raw(&j, "{", 1);
   for (unsigned l = 0; l < 2; l++) {
      const struct air_md *n = entry->num_ops > l + 1 && entry->ops[l + 1] && entry->ops[l + 1]->kind == AIR_MD_NODE ?
                               entry->ops[l + 1] : NULL;
      if (l == 0) {   /* colour targets a fragment function writes */
         uint64_t mask = 0;
         for (unsigned i = 0; n && i < n->num_ops; i++) {
            uint64_t t;
            if (n->ops[i] && n->ops[i]->kind == AIR_MD_NODE && md_key_int(n->ops[i], "air.render_target", &t) && t < 32)
               mask |= 1u << t;
         }
         jw_num(&j, "targets", mask);
         continue;
      }
      jw_open(&j, "arguments", '[');
      for (unsigned i = 0; n && i < n->num_ops; i++) {
         const struct air_md *d = n->ops[i];
         if (!d || d->kind != AIR_MD_NODE || (md_key(d, "air.buffer") < 0 && md_key(d, "air.texture") < 0 &&
             md_key(d, "air.sampler") < 0 && md_key(d, "air.indirect_buffer") < 0))
            continue;
         jw_open(&j, NULL, '{');
         reflect_argument(&j, d, 0);
         jw_close(&j, '}');
      }
      jw_close(&j, ']');
      jw_open(&j, "attributes", '[');
      for (unsigned i = 0; n && i < n->num_ops; i++) {
         const struct air_md *d = n->ops[i];
         if (!d || d->kind != AIR_MD_NODE || md_key(d, "air.vertex_input") < 0)
            continue;
         uint64_t index = 0;
         md_key_int(d, "air.location_index", &index);
         const char *type = md_key_str(d, "air.arg_type_name"), *name = md_key_str(d, "air.arg_name");
         jw_open(&j, NULL, '{');
         jw_str(&j, "name", name ? name : "");
         jw_num(&j, "index", index);
         jw_num(&j, "data", metal_data_type(type));
         jw_num(&j, "active", md_key(d, "air.arg_unused") < 0);
         jw_close(&j, '}');
      }
      jw_close(&j, ']');
   }
   jw_open(&j, "constants", '[');
   const struct air_named_md *fc = named_md(m, "air.function_constants");
   for (unsigned i = 0; fc && i < fc->num_ops; i++) {
      uint64_t index = 0;
      bool found = false;
      for (unsigned k = 1; !found && k < (fc->ops[i] ? fc->ops[i]->num_ops : 0); k++)
         found = md_int(fc->ops[i], k, &index);
      if (!found)
         continue;
      jw_open(&j, NULL, '{');
      jw_str(&j, "name", md_str(fc->ops[i], 2) ? md_str(fc->ops[i], 2) : "");
      jw_num(&j, "index", index);
      jw_num(&j, "data", metal_data_type(md_str(fc->ops[i], 1)));
      jw_close(&j, '}');
   }
   jw_close(&j, ']');
   jw_raw(&j, "}", 1);
   ralloc_free(ctx);
   return j.s;
}
