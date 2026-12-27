/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout Paint.
 *
 * Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * A list is read as a sequence of leaves, each under a chain of the clips and groups open round it. A group whose reference filter
 * covers foreign pixels gives its filter to a new group round each run of its other leaves; the foreign ones keep the chain without
 * it. The sequence is written out again, opening and closing what differs from one leaf to the next, so that the paint order and every
 * clip stay as they were. A picture that holds foreign pixels and others is taken apart in the same way, since an instance draws as if
 * the picture's items stood in the list. A group divided so has its filter applied to each part by itself, and its opacity and blend mode to the whole.
 */

#include "shield.h"

#include "far.h"

#include <ghoti.io/shape-scene/filter.h>
#include <ghoti.io/shape-scene/mask.h>
#include <ghoti.io/shape-scene/paint.h>
#include <ghoti.io/shape-scene/pattern.h>
#include <ghoti.io/shape-scene/projective.h>

#include <string.h>

/** No parent: at the top of a list. */
#define TOP ((size_t)-1)

static GLAYPAINT_Result from_scene(GSHSCENE_Result r) {
  switch (r) {
    case GSHSCENE_OK: return GLAYPAINT_OK;
    case GSHSCENE_ERR_OOM: return GLAYPAINT_ERR_OOM;
    case GSHSCENE_ERR_LIMIT: return GLAYPAINT_ERR_LIMIT;
    default: return GLAYPAINT_ERR_INTERNAL;
  }
}

/** Room for one more of `size` bytes in `*at`. */
static GLAYPAINT_Result grow(const GLAYPAINT_Allocator * al, void * at, size_t count, size_t * capacity, size_t size) {
  void ** array = at;
  void * made;
  size_t n;
  if (count < *capacity) {
    return GLAYPAINT_OK;
  }
  n = *capacity ? *capacity * 2 : 16;
  if (n > (size_t)-1 / size) {
    return GLAYPAINT_ERR_OOM;
  }
  if (!(made = al->calloc_fn(al->ctx, n, size))) {
    return GLAYPAINT_ERR_OOM;
  }
  if (count) {
    memcpy(made, *array, count * size);
  }
  al->free_fn(al->ctx, *array);
  *array = made;
  *capacity = n;
  return GLAYPAINT_OK;
}

static bool holds(const GLAYPAINT_Handles * h, const GSHSCENE_Resource * resource) {
  for (size_t i = 0; i < h->count; i++) {
    if (h->at[i] == resource) {
      return true;
    }
  }
  return false;
}

static GLAYPAINT_Result keep(const GLAYPAINT_Allocator * al, GLAYPAINT_Handles * h, const GSHSCENE_Resource * resource) {
  GLAYPAINT_Result r;
  if (holds(h, resource)) {
    return GLAYPAINT_OK;
  }
  if ((r = grow(al, &h->at, h->count, &h->capacity, sizeof *h->at)) != GLAYPAINT_OK) {
    return r;
  }
  h->at[h->count++] = gshscene_resource_retain(resource);
  return GLAYPAINT_OK;
}

static void drop(const GLAYPAINT_Allocator * al, GLAYPAINT_Handles * h) {
  for (size_t i = 0; i < h->count; i++) {
    gshscene_resource_release(h->at[i]);
  }
  al->free_fn(al->ctx, h->at);
  memset(h, 0, sizeof *h);
}

GLAYPAINT_Result glaypaint__shield_foreign(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield, const GSHSCENE_Resource * picture) {
  /* A picture of nothing has no pixel to keep, and every such picture is one handle. */
  return gshscene_list_count(gshscene_resource_picture(picture)) ? keep(al, &shield->foreign, picture) : GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__shield_function(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield, const GSHSCENE_Resource * filter) {
  return keep(al, &shield->functions, filter);
}

void glaypaint__shield_free(const GLAYPAINT_Allocator * al, GLAYPAINT_Shield * shield) {
  drop(al, &shield->foreign);
  drop(al, &shield->functions);
}

/** What a picture, a mask, a pattern or a filter holds, and what it was rewritten as. */
typedef struct Known {
  const GSHSCENE_Resource * resource;
  const GSHSCENE_Resource * instead[2]; ///< Rewritten, before and after foreign pixels are behind it; a reference each.
  bool inside;                          ///< Something in it is foreign.
  bool backdrop;                        ///< Something in it filters what is behind it.
} Known;

typedef struct State {
  const GLAYPAINT_Allocator * al;
  GSHSCENE_Store * store;
  const GLAYPAINT_Shield * shield;
  Known * known;
  size_t known_count, known_capacity;
  size_t written, limit; ///< Items written over all lists.
} State;

/** A clip or a group that is open round a leaf. */
typedef struct Node {
  size_t parent;
  size_t original;       ///< The node this is a copy of, or itself.
  const GSHSCENE_Item * push;
  GSHSCENE_Group group;  ///< A group's properties as they are to be written.
  const GSHSCENE_Resource * filter; ///< The reference filter the runs of its leaves are given, or NULL.
  size_t first;          ///< The first leaf under it.
  bool tainted;          ///< Every leaf under it is foreign: its mask is made of foreign pixels.
  bool split;            ///< Under a group that is being divided, itself included.
  bool opened;           ///< Written once: a backdrop is filtered once.
} Node;

typedef struct Leaf {
  size_t node;
  const GSHSCENE_Item * item;         ///< NULL: an empty clip or group, which is still to be written.
  GSHSCENE_Item copy;                 ///< The item as it is to be written.
  const GSHSCENE_Resource * resource; ///< Its resource, and the one of its paint: a reference each, or NULL.
  const GSHSCENE_Resource * paint;
  bool foreign;
} Leaf;

typedef struct Sequence {
  Node * node;
  size_t nodes, node_capacity;
  Leaf * leaf;
  size_t leaves, leaf_capacity;
} Sequence;

static void sequence_free(State * s, Sequence * q) {
  for (size_t i = 0; i < q->leaves; i++) {
    gshscene_resource_release(q->leaf[i].resource);
    gshscene_resource_release(q->leaf[i].paint);
  }
  s->al->free_fn(s->al->ctx, q->leaf);
  s->al->free_fn(s->al->ctx, q->node);
}

static GLAYPAINT_Result know(State * s, const GSHSCENE_Resource * resource, bool * inside, bool * backdrop);

/** Whether `resource` is foreign or holds what is, added to `*foreign`; a backdrop group in it to `*backdrop`. */
static GLAYPAINT_Result look(State * s, const GSHSCENE_Resource * resource, bool * foreign, bool * backdrop) {
  bool inside = false, behind = false;
  GLAYPAINT_Result r;
  if (!resource) {
    return GLAYPAINT_OK;
  }
  switch (gshscene_resource_kind(resource)) {
    case GSHSCENE_RESOURCE_PICTURE: case GSHSCENE_RESOURCE_MASK: case GSHSCENE_RESOURCE_PATTERN: case GSHSCENE_RESOURCE_FILTER: break;
    default: return GLAYPAINT_OK;
  }
  if ((r = know(s, resource, &inside, &behind)) != GLAYPAINT_OK) {
    return r;
  }
  *foreign = *foreign || inside || holds(&s->shield->foreign, resource);
  *backdrop = *backdrop || behind;
  return GLAYPAINT_OK;
}

static size_t known_at(const State * s, const GSHSCENE_Resource * resource) {
  size_t i = 0;
  while (i < s->known_count && s->known[i].resource != resource) {
    i++;
  }
  return i;
}

/** What `resource` holds. Pictures nest no deeper than the scene lets them, which bounds the recursion. */
static GLAYPAINT_Result know(State * s, const GSHSCENE_Resource * resource, bool * inside, bool * backdrop) {
  size_t at = known_at(s, resource);
  bool in = false, behind = false;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  if (at == s->known_count) {
    switch (gshscene_resource_kind(resource)) {
      case GSHSCENE_RESOURCE_PICTURE: {
        const GSHSCENE_List * list = gshscene_resource_picture(resource);
        for (size_t i = 0; r == GLAYPAINT_OK && i < gshscene_list_count(list); i++) {
          const GSHSCENE_Item * it = NULL;
          if (gshscene_list_item(list, i, &it) != GSHSCENE_OK) {
            return GLAYPAINT_ERR_INTERNAL;
          }
          behind = behind || (it->kind == GSHSCENE_ITEM_GROUP_PUSH && it->group.filter_mode == GSHSCENE_FILTER_MODE_BACKDROP);
          if ((r = look(s, it->resource, &in, &behind)) == GLAYPAINT_OK && (r = look(s, it->paint.resource, &in, &behind)) == GLAYPAINT_OK &&
              (r = look(s, it->group.soft_mask, &in, &behind)) == GLAYPAINT_OK) {
            r = look(s, it->group.filter, &in, &behind);
          }
        }
        break;
      }
      case GSHSCENE_RESOURCE_MASK: {
        GSHSCENE_Mask mask;
        r = gshscene_resource_mask(resource, &mask) == GSHSCENE_OK ? look(s, mask.picture, &in, &behind) : GLAYPAINT_ERR_INTERNAL;
        break;
      }
      case GSHSCENE_RESOURCE_PATTERN: {
        GSHSCENE_Pattern pattern;
        r = gshscene_resource_pattern(resource, &pattern) == GSHSCENE_OK ? look(s, pattern.tile, &in, &behind) : GLAYPAINT_ERR_INTERNAL;
        break;
      }
      default: {
        GSHSCENE_Filter filter;
        r = gshscene_resource_filter(resource, &filter) == GSHSCENE_OK ? look(s, filter.picture, &in, &behind) : GLAYPAINT_ERR_INTERNAL;
        break;
      }
    }
    if (r != GLAYPAINT_OK || (r = grow(s->al, &s->known, s->known_count, &s->known_capacity, sizeof *s->known)) != GLAYPAINT_OK) {
      return r;
    }
    at = s->known_count++;
    s->known[at].resource = resource;
    s->known[at].inside = in;
    s->known[at].backdrop = behind;
  }
  *inside = s->known[at].inside;
  *backdrop = s->known[at].backdrop;
  return GLAYPAINT_OK;
}

static GLAYPAINT_Result collect(State * s, const GSHSCENE_List * list, bool behind, bool split, Sequence * q);
static GLAYPAINT_Result write_list(State * s, const GSHSCENE_List * from, Sequence * q, size_t first, size_t end, GSHSCENE_List ** out);

/** `list`, written from the leaves `first` to `end` of `q`, as a picture. */
static GLAYPAINT_Result write_picture(State * s, const GSHSCENE_List * list, Sequence * q, size_t first, size_t end, const GSHSCENE_Resource ** out) {
  GSHSCENE_List * made = NULL;
  GLAYPAINT_Result r = write_list(s, list, q, first, end, &made);
  if (r == GLAYPAINT_OK) {
    r = from_scene(gshscene_store_intern_picture(s->store, made, out));
  }
  gshscene_list_destroy(made);
  return r;
}

/** The picture, mask or pattern to draw in place of `resource` (its own handle where nothing in it changes), with a reference. */
static GLAYPAINT_Result rewritten(State * s, const GSHSCENE_Resource * resource, bool behind, const GSHSCENE_Resource ** out) {
  bool inside = false, backdrop = false;
  GLAYPAINT_Result r;
  *out = NULL;
  if (!resource) {
    return GLAYPAINT_OK;
  }
  switch (gshscene_resource_kind(resource)) {
    case GSHSCENE_RESOURCE_PICTURE: case GSHSCENE_RESOURCE_MASK: case GSHSCENE_RESOURCE_PATTERN: break;
    default: *out = gshscene_resource_retain(resource); return GLAYPAINT_OK;
  }
  if ((r = know(s, resource, &inside, &backdrop)) != GLAYPAINT_OK) {
    return r;
  }
  if (!inside && !(behind && backdrop)) {
    *out = gshscene_resource_retain(resource);
    return GLAYPAINT_OK;
  }
  if (s->known[known_at(s, resource)].instead[behind]) {
    *out = gshscene_resource_retain(s->known[known_at(s, resource)].instead[behind]);
    return GLAYPAINT_OK;
  }
  if (gshscene_resource_kind(resource) == GSHSCENE_RESOURCE_PICTURE) {
    const GSHSCENE_List * list = gshscene_resource_picture(resource);
    Sequence q = {0};
    if ((r = collect(s, list, behind, false, &q)) == GLAYPAINT_OK) {
      r = write_picture(s, list, &q, 0, q.leaves, out);
    }
    sequence_free(s, &q);
  }
  else if (gshscene_resource_kind(resource) == GSHSCENE_RESOURCE_MASK) {
    GSHSCENE_Mask mask;
    const GSHSCENE_Resource * picture = NULL;
    if (gshscene_resource_mask(resource, &mask) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = rewritten(s, mask.picture, behind, &picture)) == GLAYPAINT_OK) {
      mask.picture = picture;
      r = from_scene(gshscene_store_intern_mask(s->store, &mask, out));
    }
    gshscene_resource_release(picture);
  }
  else {
    GSHSCENE_Pattern pattern;
    const GSHSCENE_Resource * tile = NULL;
    if (gshscene_resource_pattern(resource, &pattern) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if ((r = rewritten(s, pattern.tile, behind, &tile)) == GLAYPAINT_OK) {
      pattern.tile = tile;
      r = from_scene(gshscene_store_intern_pattern(s->store, &pattern, out));
    }
    gshscene_resource_release(tile);
  }
  if (r == GLAYPAINT_OK) {
    s->known[known_at(s, resource)].instead[behind] = gshscene_resource_retain(*out);
  }
  return r;
}

static GLAYPAINT_Result add_node(State * s, Sequence * q, const Node * node, size_t * id) {
  GLAYPAINT_Result r = grow(s->al, &q->node, q->nodes, &q->node_capacity, sizeof *q->node);
  if (r == GLAYPAINT_OK) {
    *id = q->nodes++;
    q->node[*id] = *node;
  }
  return r;
}

static GLAYPAINT_Result add_leaf(State * s, Sequence * q, const Leaf * leaf) {
  GLAYPAINT_Result r = grow(s->al, &q->leaf, q->leaves, &q->leaf_capacity, sizeof *q->leaf);
  if (r == GLAYPAINT_OK) {
    q->leaf[q->leaves++] = *leaf;
  }
  return r;
}

/** Give each run of the leaves of node `id` that are not foreign a group with its filter. */
static GLAYPAINT_Result divide(State * s, Sequence * q, size_t id) {
  const size_t before = q->nodes; /* the nodes that are copied from */
  size_t * copy, * chain;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  copy = s->al->calloc_fn(s->al->ctx, before, sizeof *copy);
  chain = s->al->calloc_fn(s->al->ctx, before, sizeof *chain);
  if (!copy || !chain) {
    r = GLAYPAINT_ERR_OOM;
  }
  for (size_t i = q->node[id].first; r == GLAYPAINT_OK && i < q->leaves;) {
    Node group;
    size_t filtered;
    if (q->leaf[i].foreign) {
      i++;
      continue;
    }
    memset(&group, 0, sizeof group);
    group.parent = id;
    group.push = q->node[id].push;
    group.group.opacity = 1.0;
    group.group.composite = GSHSCENE_COMPOSITE_SRC_OVER;
    group.group.filter = q->node[id].filter;
    group.original = q->nodes;
    r = add_node(s, q, &group, &filtered);
    /* The chain of each leaf of the run, from the divided group down, is copied under the filtered one; what two share is copied once.
       (A copy of this run has an index past `filtered`, and one of an earlier run has not.) */
    for (; r == GLAYPAINT_OK && i < q->leaves && !q->leaf[i].foreign; i++) {
      size_t n = 0, under = filtered;
      for (size_t k = q->leaf[i].node; k != id; k = q->node[k].parent) {
        if (copy[k] > filtered) {
          under = copy[k];
          break;
        }
        chain[n++] = k;
      }
      while (r == GLAYPAINT_OK && n) {
        const size_t at = chain[--n];
        Node node = q->node[at];
        size_t made;
        node.parent = under;
        if ((r = add_node(s, q, &node, &made)) == GLAYPAINT_OK) {
          copy[at] = under = made;
        }
      }
      q->leaf[i].node = under;
    }
  }
  s->al->free_fn(s->al->ctx, copy);
  s->al->free_fn(s->al->ctx, chain);
  return r;
}

/** The leaf or leaves that item `it` is, under `node`. */
static GLAYPAINT_Result add_item(State * s, const GSHSCENE_Item * it, size_t node, bool * behind, bool split, Sequence * q) {
  const bool tainted = node != TOP && q->node[node].tainted;
  Leaf leaf;
  bool foreign = tainted, backdrop = false, painted = tainted;
  GLAYPAINT_Result r;
  memset(&leaf, 0, sizeof leaf);
  leaf.node = node;
  leaf.item = it;
  leaf.copy = *it;
  if ((r = look(s, it->resource, &foreign, &backdrop)) != GLAYPAINT_OK || (r = look(s, it->paint.resource, &painted, &backdrop)) != GLAYPAINT_OK) {
    return r;
  }
  /* A picture that holds foreign pixels among others is taken apart, so that the others are filtered. */
  if (split && !painted && foreign && !tainted && (it->kind == GSHSCENE_ITEM_INSTANCE || it->kind == GSHSCENE_ITEM_PROJECTIVE) &&
      !holds(&s->shield->foreign, it->resource)) {
    const GSHSCENE_List * list = gshscene_resource_picture(it->resource);
    Sequence inner = {0};
    r = collect(s, list, *behind, true, &inner);
    for (size_t i = 0, end = 0; r == GLAYPAINT_OK && i < inner.leaves; i = end) {
      Leaf part = leaf;
      for (end = i + 1; end < inner.leaves && inner.leaf[end].foreign == inner.leaf[i].foreign; end++) {
      }
      part.foreign = inner.leaf[i].foreign;
      if ((r = write_picture(s, list, &inner, i, end, &part.resource)) == GLAYPAINT_OK && (r = add_leaf(s, q, &part)) != GLAYPAINT_OK) {
        gshscene_resource_release(part.resource);
      }
      *behind = *behind || part.foreign;
    }
    sequence_free(s, &inner);
    return r;
  }
  if ((r = rewritten(s, it->resource, *behind, &leaf.resource)) == GLAYPAINT_OK && (r = rewritten(s, it->paint.resource, *behind, &leaf.paint)) == GLAYPAINT_OK) {
    leaf.foreign = foreign || painted;
    *behind = *behind || leaf.foreign;
    r = add_leaf(s, q, &leaf);
  }
  if (r != GLAYPAINT_OK) {
    gshscene_resource_release(leaf.resource);
    gshscene_resource_release(leaf.paint);
  }
  return r;
}

/** The leaves of `list`, in `q`. `behind`: foreign pixels are under it; `split`: it is being taken apart. */
static GLAYPAINT_Result collect(State * s, const GSHSCENE_List * list, bool behind, bool split, Sequence * q) {
  const size_t n = gshscene_list_count(list);
  size_t open = TOP;
  GLAYPAINT_Result r = GLAYPAINT_OK;
  for (size_t i = 0; r == GLAYPAINT_OK && i < n; i++) {
    const GSHSCENE_Item * it = NULL;
    if (gshscene_list_item(list, i, &it) != GSHSCENE_OK) {
      return GLAYPAINT_ERR_INTERNAL;
    }
    if (it->kind == GSHSCENE_ITEM_CLIP_PUSH || it->kind == GSHSCENE_ITEM_GROUP_PUSH) {
      Node node;
      size_t id;
      memset(&node, 0, sizeof node);
      node.parent = open;
      node.original = q->nodes;
      node.push = it;
      node.first = q->leaves;
      node.split = open == TOP ? split : q->node[open].split;
      node.tainted = open != TOP && q->node[open].tainted;
      if (it->kind == GSHSCENE_ITEM_GROUP_PUSH) {
        bool covers = false, made_of = false, backdrop = false;
        node.group = it->group;
        if ((r = look(s, it->group.soft_mask, &made_of, &backdrop)) != GLAYPAINT_OK ||
            (r = look(s, it->group.filter, &covers, &backdrop)) != GLAYPAINT_OK) {
          break;
        }
        node.tainted = node.tainted || made_of;
        if (node.group.filter && !holds(&s->shield->functions, node.group.filter)) {
          /* A reference filter. One that draws foreign pixels of its own, or reads a backdrop that has some, is not applied. */
          if (covers || (node.group.filter_mode == GSHSCENE_FILTER_MODE_BACKDROP && behind)) {
            node.group.filter = NULL;
            node.group.filter_mode = GSHSCENE_FILTER_MODE_OWN;
          }
          else if (node.group.filter_mode == GSHSCENE_FILTER_MODE_OWN) {
            node.filter = node.group.filter;
            node.group.filter = NULL;
            node.split = true;
          }
        }
      }
      if ((r = add_node(s, q, &node, &id)) == GLAYPAINT_OK) {
        open = id;
      }
    }
    else if (it->kind == GSHSCENE_ITEM_CLIP_POP || it->kind == GSHSCENE_ITEM_GROUP_POP) {
      if (open == TOP) {
        return GLAYPAINT_ERR_INTERNAL;
      }
      if (q->leaves == q->node[open].first) {
        Leaf empty;
        memset(&empty, 0, sizeof empty);
        empty.node = open;
        r = add_leaf(s, q, &empty);
      }
      if (r == GLAYPAINT_OK && q->node[open].filter) {
        r = divide(s, q, open);
      }
      open = q->node[open].parent;
    }
    else {
      r = add_item(s, it, open, &behind, open == TOP ? split : q->node[open].split, q);
    }
  }
  return r;
}

static GLAYPAINT_Result write_item(State * s, GSHSCENE_List * list, const GSHSCENE_Item * it, const GSHSCENE_Resource * resource) {
  if (s->written++ >= s->limit) {
    return GLAYPAINT_ERR_LIMIT;
  }
  return from_scene(glaypaint__record(list, it, resource));
}

/** Open or close node `id` in `list`. */
static GLAYPAINT_Result write_node(State * s, GSHSCENE_List * list, Sequence * q, size_t id, bool opening, bool behind) {
  Node * node = &q->node[id];
  GSHSCENE_Item item = *node->push;
  const GSHSCENE_Resource * resource = NULL;
  GLAYPAINT_Result r;
  if (!opening) {
    memset(&item, 0, sizeof item);
    item.kind = node->push->kind == GSHSCENE_ITEM_CLIP_PUSH ? GSHSCENE_ITEM_CLIP_POP : GSHSCENE_ITEM_GROUP_POP;
    return write_item(s, list, &item, NULL);
  }
  if (item.kind == GSHSCENE_ITEM_GROUP_PUSH) {
    item.group = node->group;
    if (q->node[node->original].opened && item.group.filter_mode == GSHSCENE_FILTER_MODE_BACKDROP) {
      item.group.filter = NULL;
      item.group.filter_mode = GSHSCENE_FILTER_MODE_OWN;
    }
    q->node[node->original].opened = true;
    if ((r = rewritten(s, item.group.soft_mask, behind, &resource)) != GLAYPAINT_OK) {
      return r;
    }
    item.group.soft_mask = resource;
  }
  r = write_item(s, list, &item, item.resource);
  gshscene_resource_release(resource);
  return r;
}

/** A new closed list of the leaves `first` to `end` of `q`, with the foreground and palette of `from`. */
static GLAYPAINT_Result write_list(State * s, const GSHSCENE_List * from, Sequence * q, size_t first, size_t end, GSHSCENE_List ** out) {
  GSHSCENE_List * list = NULL;
  GSHSCENE_Color foreground;
  size_t * open = NULL, * chain = NULL;
  size_t depth = 0;
  bool behind = false;
  GLAYPAINT_Result r;
  *out = NULL;
  for (size_t i = 0; i < q->nodes; i++) {
    q->node[i].opened = false;
  }
  open = s->al->calloc_fn(s->al->ctx, q->nodes + 1, sizeof *open);
  chain = s->al->calloc_fn(s->al->ctx, q->nodes + 1, sizeof *chain);
  r = open && chain ? from_scene(gshscene_list_create(NULL, NULL, s->store, &list)) : GLAYPAINT_ERR_OOM;
  if (r == GLAYPAINT_OK && gshscene_list_foreground(from, &foreground) == GSHSCENE_OK) {
    r = from_scene(gshscene_list_set_foreground(list, &foreground));
  }
  if (r == GLAYPAINT_OK && gshscene_list_palette(from)) {
    r = from_scene(gshscene_list_set_palette(list, gshscene_list_palette(from)));
  }
  for (size_t i = first; r == GLAYPAINT_OK && i < end; i++) {
    const Leaf * leaf = &q->leaf[i];
    size_t n = 0, same = 0;
    for (size_t k = leaf->node; k != TOP; k = q->node[k].parent) {
      chain[n++] = k;
    }
    while (same < depth && same < n && open[same] == chain[n - 1 - same]) {
      same++;
    }
    while (r == GLAYPAINT_OK && depth > same) {
      r = write_node(s, list, q, open[--depth], false, behind);
    }
    while (r == GLAYPAINT_OK && depth < n) {
      open[depth] = chain[n - 1 - depth];
      r = write_node(s, list, q, open[depth++], true, behind);
    }
    if (r == GLAYPAINT_OK && leaf->item) {
      GSHSCENE_Item item = leaf->copy;
      item.paint.resource = leaf->paint;
      r = write_item(s, list, &item, leaf->resource);
      behind = behind || leaf->foreign;
    }
  }
  while (r == GLAYPAINT_OK && depth) {
    r = write_node(s, list, q, open[--depth], false, behind);
  }
  if (r == GLAYPAINT_OK) {
    r = from_scene(gshscene_list_close(list));
  }
  s->al->free_fn(s->al->ctx, open);
  s->al->free_fn(s->al->ctx, chain);
  if (r != GLAYPAINT_OK) {
    gshscene_list_destroy(list);
    return r;
  }
  *out = list;
  return GLAYPAINT_OK;
}

GLAYPAINT_Result glaypaint__shield_apply(const GLAYPAINT_Allocator * al, GSHSCENE_Store * store, const GLAYPAINT_Shield * shield,
    size_t limit, GSHSCENE_List ** list) {
  State s = {al, store, shield, NULL, 0, 0, 0, limit};
  Sequence q = {0};
  GSHSCENE_List * made = NULL;
  GLAYPAINT_Result r;
  if (!shield->foreign.count) {
    return GLAYPAINT_OK;
  }
  if ((r = collect(&s, *list, false, false, &q)) == GLAYPAINT_OK) {
    r = write_list(&s, *list, &q, 0, q.leaves, &made);
  }
  sequence_free(&s, &q);
  for (size_t i = 0; i < s.known_count; i++) {
    gshscene_resource_release(s.known[i].instead[0]);
    gshscene_resource_release(s.known[i].instead[1]);
  }
  al->free_fn(al->ctx, s.known);
  if (r == GLAYPAINT_OK) {
    gshscene_list_destroy(*list);
    *list = made;
  }
  return r;
}
