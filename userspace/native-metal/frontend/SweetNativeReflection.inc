/* SPDX-License-Identifier: MIT
 * What a pipeline takes, for applications that ask (MTLPipelineOptionArgumentInfo): Unity and SceneKit find a shader's
 * buffers and textures by name this way. The answers come from the shader itself (rwa_reflect, air_reflect.inc), put
 * into subclasses of Metal's own abstract classes. Included in SweetNativeMetal.m, before SweetNativeLibrary.inc. */

enum { SWEET_TYPE_STRUCT = 1, SWEET_TYPE_ARRAY = 2, SWEET_TYPE_TEXTURE = 58, SWEET_TYPE_SAMPLER = 59, SWEET_TYPE_POINTER = 60 };

static id sweet_struct_type(NSDictionary *of);
static NSUInteger sweet_num(NSDictionary *d, NSString *key) { return [[d objectForKey:key] unsignedIntegerValue]; }
/* the type of one element: a struct with members, a resource of an argument buffer, or a number */
static NSUInteger sweet_element_type(NSDictionary *d)
{
	NSDictionary *a = [d objectForKey:@"argument"];
	if (a != nil) {
		NSString *kind = [a objectForKey:@"kind"];
		if ([kind isEqualToString:@"buffer"]) { return SWEET_TYPE_POINTER; }
		if ([kind isEqualToString:@"texture"]) { return SWEET_TYPE_TEXTURE; }
		if ([kind isEqualToString:@"sampler"]) { return SWEET_TYPE_SAMPLER; }
	}
	return [d objectForKey:@"members"] != nil ? SWEET_TYPE_STRUCT : sweet_num(d, @"data");
}
static BOOL sweet_is_array(NSDictionary *d)
{
	return sweet_num(d, @"count") > ([d objectForKey:@"argument"] != nil ? 1 : 0) ||
	       sweet_num([d objectForKey:@"argument"], @"count") > 1;
}

@interface SweetPointerType : MTLPointerType { @public NSDictionary *_d; id _struct; }
@end
@implementation SweetPointerType
- (void)dealloc { [_d release]; [_struct release]; [super dealloc]; }
- (MTLDataType)dataType { return (MTLDataType)SWEET_TYPE_POINTER; }
- (MTLDataType)elementType { return (MTLDataType)([_d objectForKey:@"members"] != nil ? SWEET_TYPE_STRUCT : sweet_num(_d, @"data")); }
- (MTLArgumentAccess)access { return (MTLArgumentAccess)sweet_num(_d, @"access"); }
- (NSUInteger)alignment { return sweet_num(_d, @"align"); }
- (NSUInteger)dataSize { return sweet_num(_d, @"size"); }
- (BOOL)elementIsArgumentBuffer { return sweet_num(_d, @"set") != 0; }
- (MTLStructType *)elementStructType { return _struct; }
- (MTLArrayType *)elementArrayType { return nil; }
@end
static id sweet_pointer_type(NSDictionary *d)
{
	SweetPointerType *t = [SweetPointerType new];
	t->_d = [d retain];
	t->_struct = [sweet_struct_type(d) retain];
	return [t autorelease];
}

@interface SweetTextureReferenceType : MTLTextureReferenceType { @public NSDictionary *_d; }
@end
@implementation SweetTextureReferenceType
- (void)dealloc { [_d release]; [super dealloc]; }
- (MTLDataType)dataType { return (MTLDataType)SWEET_TYPE_TEXTURE; }
- (MTLDataType)textureDataType { return (MTLDataType)sweet_num(_d, @"texel"); }
- (MTLTextureType)textureType { return (MTLTextureType)sweet_num(_d, @"texture"); }
- (MTLArgumentAccess)access { return (MTLArgumentAccess)sweet_num(_d, @"access"); }
- (BOOL)isDepthTexture { return sweet_num(_d, @"depth") != 0; }
@end
static id sweet_texture_type(NSDictionary *d)
{
	SweetTextureReferenceType *t = [SweetTextureReferenceType new];
	t->_d = [d retain];
	return [t autorelease];
}

@interface SweetArrayType : MTLArrayType { @public NSDictionary *_d; id _struct, _pointer, _texture; }
@end
@implementation SweetArrayType
- (void)dealloc { [_d release]; [_struct release]; [_pointer release]; [_texture release]; [super dealloc]; }
- (MTLDataType)dataType { return (MTLDataType)SWEET_TYPE_ARRAY; }
- (NSUInteger)arrayLength { return MAX(sweet_num(_d, @"count"), sweet_num([_d objectForKey:@"argument"], @"count")); }
- (MTLDataType)elementType { return (MTLDataType)sweet_element_type(_d); }
- (NSUInteger)stride { return sweet_num(_d, @"size"); }
- (NSUInteger)argumentIndexStride { return [_d objectForKey:@"argument"] != nil ? 1 : 0; }
- (MTLStructType *)elementStructType { return _struct; }
- (MTLArrayType *)elementArrayType { return nil; }
- (MTLPointerType *)elementPointerType { return _pointer; }
- (MTLTextureReferenceType *)elementTextureReferenceType { return _texture; }
@end

@interface SweetStructMember : MTLStructMember { @public NSDictionary *_d; id _struct, _array, _pointer, _texture; }
@end
@implementation SweetStructMember
- (void)dealloc { [_d release]; [_struct release]; [_array release]; [_pointer release]; [_texture release]; [super dealloc]; }
- (NSString *)name { return [_d objectForKey:@"name"]; }
- (NSUInteger)offset { return sweet_num(_d, @"offset"); }
- (MTLDataType)dataType { return (MTLDataType)(_array != nil ? SWEET_TYPE_ARRAY : sweet_element_type(_d)); }
- (MTLStructType *)structType { return _struct; }
- (MTLArrayType *)arrayType { return _array; }
- (MTLPointerType *)pointerType { return _pointer; }
- (MTLTextureReferenceType *)textureReferenceType { return _texture; }
- (NSUInteger)argumentIndex { return sweet_num([_d objectForKey:@"argument"], @"index"); }
- (NSString *)description {
	return [NSString stringWithFormat:@"%@: offset %lu, type %lu", [self name], (unsigned long)[self offset], (unsigned long)[self dataType]];
}
@end
static id sweet_struct_member(NSDictionary *d)
{
	SweetStructMember *m = [SweetStructMember new];
	const NSUInteger type = sweet_element_type(d);
	id s = type == SWEET_TYPE_STRUCT ? sweet_struct_type(d) : nil;
	id p = type == SWEET_TYPE_POINTER ? sweet_pointer_type([d objectForKey:@"argument"]) : nil;
	id t = type == SWEET_TYPE_TEXTURE ? sweet_texture_type([d objectForKey:@"argument"]) : nil;
	m->_d = [d retain];
	if (sweet_is_array(d)) {
		SweetArrayType *a = [SweetArrayType new];
		a->_d = [d retain]; a->_struct = [s retain]; a->_pointer = [p retain]; a->_texture = [t retain];
		m->_array = a;
	} else {
		m->_struct = [s retain]; m->_pointer = [p retain]; m->_texture = [t retain];
	}
	return [m autorelease];
}

@interface SweetStructType : MTLStructType { @public NSArray *_members; }
@end
@implementation SweetStructType
- (void)dealloc { [_members release]; [super dealloc]; }
- (MTLDataType)dataType { return (MTLDataType)SWEET_TYPE_STRUCT; }
- (NSArray *)members { return _members; }
- (MTLStructMember *)memberByName:(NSString *)name {
	for (MTLStructMember *m in _members) {
		if ([[m name] isEqualToString:name]) { return m; }
	}
	return nil;
}
- (NSString *)description { return [_members description]; }
@end
static id sweet_struct_type(NSDictionary *of)
{
	NSArray *members = [of objectForKey:@"members"];
	if (members == nil) { return nil; }
	NSMutableArray *made = [NSMutableArray arrayWithCapacity:[members count]];
	for (NSDictionary *m in members) { [made addObject:sweet_struct_member(m)]; }
	SweetStructType *t = [SweetStructType new];
	t->_members = [made copy];
	return [t autorelease];
}

/* One argument, which is also iOS 16's binding of the same thing */
@interface SweetArgument : MTLArgument { @public NSDictionary *_d; id _struct, _pointer; }
@end
@implementation SweetArgument
+ (void)load {
	static const char *const names[] = { "MTLBinding", "MTLBufferBinding", "MTLTextureBinding", "MTLThreadgroupBinding" };
	for (unsigned i = 0; i < 4; i++) {
		Protocol *p = objc_getProtocol(names[i]);
		if (p != NULL) { class_addProtocol(self, p); }
	}
}
- (void)dealloc { [_d release]; [_struct release]; [_pointer release]; [super dealloc]; }
- (NSString *)name { return [_d objectForKey:@"name"]; }
- (MTLArgumentType)type {
	NSString *kind = [_d objectForKey:@"kind"];
	return (MTLArgumentType)([kind isEqualToString:@"threadgroup"] ? 1 : [kind isEqualToString:@"texture"] ? 2 :
	                         [kind isEqualToString:@"sampler"] ? 3 : 0);
}
- (MTLArgumentAccess)access { return (MTLArgumentAccess)sweet_num(_d, @"access"); }
- (NSUInteger)index { return sweet_num(_d, @"index"); }
- (BOOL)isActive { return sweet_num(_d, @"active") != 0; }
- (BOOL)isUsed { return [self isActive]; }
- (BOOL)isArgument { return YES; }
- (NSUInteger)bufferAlignment { return sweet_num(_d, @"align"); }
- (NSUInteger)bufferDataSize { return sweet_num(_d, @"size"); }
- (MTLDataType)bufferDataType { return (MTLDataType)(_struct != nil ? SWEET_TYPE_STRUCT : sweet_num(_d, @"data")); }
- (MTLStructType *)bufferStructType { return _struct; }
- (MTLPointerType *)bufferPointerType { return _pointer; }
- (NSUInteger)threadgroupMemoryAlignment { return sweet_num(_d, @"align"); }
- (NSUInteger)threadgroupMemoryDataSize { return sweet_num(_d, @"size"); }
- (MTLTextureType)textureType { return (MTLTextureType)sweet_num(_d, @"texture"); }
- (MTLDataType)textureDataType { return (MTLDataType)sweet_num(_d, @"texel"); }
- (BOOL)isDepthTexture { return sweet_num(_d, @"depth") != 0; }
- (NSUInteger)arrayLength { return MAX(sweet_num(_d, @"count"), 1); }
- (NSString *)description {
	return [NSString stringWithFormat:@"%@: type %lu, index %lu, access %lu, %@", [self name], (unsigned long)[self type],
	                                  (unsigned long)[self index], (unsigned long)[self access], [self isActive] ? @"active" : @"unused"];
}
@end
static id sweet_argument(NSDictionary *d)
{
	SweetArgument *a = [SweetArgument new];
	NSString *kind = [d objectForKey:@"kind"];
	a->_d = [d retain];
	if ([kind isEqualToString:@"buffer"] || [kind isEqualToString:@"threadgroup"]) {
		a->_struct = [sweet_struct_type(d) retain];
		if ([kind isEqualToString:@"buffer"]) { a->_pointer = [sweet_pointer_type(d) retain]; }
	}
	return [a autorelease];
}

@interface SweetVertexAttribute : MTLVertexAttribute { @public NSDictionary *_d; }
@end
@implementation SweetVertexAttribute
- (void)dealloc { [_d release]; [super dealloc]; }
- (NSString *)name { return [_d objectForKey:@"name"]; }
- (NSUInteger)attributeIndex { return sweet_num(_d, @"index"); }
- (MTLDataType)attributeType { return (MTLDataType)sweet_num(_d, @"data"); }
- (BOOL)isActive { return sweet_num(_d, @"active") != 0; }
- (BOOL)isPatchData { return NO; }
- (BOOL)isPatchControlPointData { return NO; }
@end
@interface SweetAttribute : MTLAttribute { @public NSDictionary *_d; }
@end
@implementation SweetAttribute
- (void)dealloc { [_d release]; [super dealloc]; }
- (NSString *)name { return [_d objectForKey:@"name"]; }
- (NSUInteger)attributeIndex { return sweet_num(_d, @"index"); }
- (MTLDataType)attributeType { return (MTLDataType)sweet_num(_d, @"data"); }
- (BOOL)isActive { return sweet_num(_d, @"active") != 0; }
- (BOOL)isPatchData { return NO; }
- (BOOL)isPatchControlPointData { return NO; }
@end
@interface SweetFunctionConstant : MTLFunctionConstant { @public NSDictionary *_d; }
@end
@implementation SweetFunctionConstant
- (void)dealloc { [_d release]; [super dealloc]; }
- (NSString *)name { return [_d objectForKey:@"name"]; }
- (NSUInteger)index { return sweet_num(_d, @"index"); }
- (MTLDataType)type { return (MTLDataType)sweet_num(_d, @"data"); }
- (BOOL)required { return YES; }
@end

/* {"arguments": [...], "attributes": [...], "constants": [...], "targets": n} of a function's bitcode */
static NSDictionary *sweet_reflect(NSData *air)
{
	char *text = rwa_reflect([air bytes], [air length]);
	if (text == NULL) { return nil; }
	NSData *json = [NSData dataWithBytes:text length:strlen(text)];
	rwa_reflect_free(text);
	NSError *error = nil;
	id found = [NSJSONSerialization JSONObjectWithData:json options:0 error:&error];
	return [found isKindOfClass:[NSDictionary class]] ? found : nil;
}
static NSArray *sweet_arguments(id function, id vertexDescriptor)
{
	NSMutableArray *list = [NSMutableArray array];
	NSDictionary *d = function != nil ? sweet_reflect([function bitcodeData]) : nil;
	for (NSDictionary *a in [d objectForKey:@"arguments"]) { [list addObject:sweet_argument(a)]; }
	/* the buffers the vertex descriptor reads the attributes from */
	if (vertexDescriptor != nil && [[d objectForKey:@"attributes"] count] > 0) {
		unsigned seen = 0;
		for (NSDictionary *a in [d objectForKey:@"attributes"]) {
			MTLVertexAttributeDescriptor *at = [[vertexDescriptor attributes] objectAtIndexedSubscript:sweet_num(a, @"index")];
			const NSUInteger buffer = [at bufferIndex];
			if ([at format] == MTLVertexFormatInvalid || buffer >= 31 || (seen & (1u << buffer))) { continue; }
			seen |= 1u << buffer;
			MTLVertexBufferLayoutDescriptor *lay = [[vertexDescriptor layouts] objectAtIndexedSubscript:buffer];
			[list addObject:sweet_argument(@{ @"kind": @"buffer", @"name": [NSString stringWithFormat:@"vertexBuffer.%lu", (unsigned long)buffer],
			                                  @"index": @(buffer), @"count": @1, @"access": @0, @"active": @1, @"align": @4,
			                                  @"size": @([lay stride]), @"data": @0 })];
		}
	}
	return list;
}

@interface SweetRenderReflection : MTLRenderPipelineReflection { @public NSArray *_vertex, *_fragment; }
@end
@implementation SweetRenderReflection
- (void)dealloc { [_vertex release]; [_fragment release]; [super dealloc]; }
- (NSArray *)vertexArguments { return _vertex; }
- (NSArray *)fragmentArguments { return _fragment; }
- (NSArray *)tileArguments { return nil; }
- (NSArray *)objectArguments { return nil; }
- (NSArray *)meshArguments { return nil; }
- (NSArray *)vertexBindings { return _vertex; }
- (NSArray *)fragmentBindings { return _fragment; }
- (NSArray *)tileBindings { return @[]; }
- (NSArray *)objectBindings { return @[]; }
- (NSArray *)meshBindings { return @[]; }
- (NSArray *)vertexBuiltInArguments { return @[]; }
- (NSString *)description { return [NSString stringWithFormat:@"vertex %@ fragment %@", _vertex, _fragment]; }
@end
@interface SweetComputeReflection : MTLComputePipelineReflection { @public NSArray *_arguments; }
@end
@implementation SweetComputeReflection
- (void)dealloc { [_arguments release]; [super dealloc]; }
- (NSArray *)arguments { return _arguments; }
- (NSArray *)bindings { return _arguments; }
- (NSArray *)builtInArguments { return @[]; }
- (NSString *)description { return [NSString stringWithFormat:@"kernel %@", _arguments]; }
@end
/* autoreleased, as Metal's; nil when the pipeline was not made */
static id sweet_render_reflection(id state, id descriptor)
{
	if (state == nil) { return nil; }
	SweetRenderReflection *r = [SweetRenderReflection new];
	r->_vertex = [sweet_arguments([descriptor vertexFunction], [descriptor vertexDescriptor]) copy];
	r->_fragment = [sweet_arguments([descriptor fragmentFunction], nil) copy];
	return [r autorelease];
}
static id sweet_compute_reflection(id state, id function)
{
	if (state == nil) { return nil; }
	SweetComputeReflection *r = [SweetComputeReflection new];
	r->_arguments = [sweet_arguments(function, nil) copy];
	return [r autorelease];
}
/* a function's own lists: vertexAttributes, stageInputAttributes, functionConstantsDictionary */
static NSArray *sweet_attributes(NSData *air, BOOL vertex)
{
	NSMutableArray *list = [NSMutableArray array];
	for (NSDictionary *a in [sweet_reflect(air) objectForKey:@"attributes"]) {
		if (vertex) {
			SweetVertexAttribute *v = [SweetVertexAttribute new]; v->_d = [a retain]; [list addObject:v]; [v release];
		} else {
			SweetAttribute *v = [SweetAttribute new]; v->_d = [a retain]; [list addObject:v]; [v release];
		}
	}
	return list;
}
static NSDictionary *sweet_function_constants(NSData *air)
{
	NSMutableDictionary *all = [NSMutableDictionary dictionary];
	for (NSDictionary *a in [sweet_reflect(air) objectForKey:@"constants"]) {
		SweetFunctionConstant *c = [SweetFunctionConstant new];
		c->_d = [a retain];
		[all setObject:c forKey:[a objectForKey:@"name"]];
		[c release];
	}
	return all;
}
