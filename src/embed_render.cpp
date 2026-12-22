#include "embed_view.h"

namespace yurba
{
	namespace embed
	{
		namespace
		{
			uint64_t now_us()
			{
				static LARGE_INTEGER freq = []
				{
					LARGE_INTEGER f;
					QueryPerformanceFrequency(&f);
					return f;
				}();

				LARGE_INTEGER t;
				QueryPerformanceCounter(&t);

				return (uint64_t) (t.QuadPart * 1000000 / freq.QuadPart);
			}
		} // namespace

		void view::impl::reset_tiles(const html::render::tile_geometry& geo)
		{
			if(raster) raster->drop();
			schedule.reset(geo);
			pool.clear();
			{
				std::lock_guard<std::mutex> guard(scene->lock);
				scene->tiles.clear();
				scene->changed.clear();
				scene->generation = geo.generation;
				scene->tile_w = geo.w;
				scene->tile_h = geo.h;
				scene->tile_left = geo.left;
			}

			damage_all();
			shown_valid = false;
			moved = true;
		}

		void view::impl::damage_fixed_boxes(page* p, int top, int left)
		{
			// a sticky box's old position is unknown
			if(p->m_doc->has_sticky())
			{
				damage_all();
				return;
			}

			float s = opt.scale;

			html::position::vector boxes;
			p->m_doc->get_fixed_boxes(boxes);

			for(const auto& b : boxes)
			{
				for(int t : {shown_top, top})
				{
					RECT r = {(LONG) std::floor((float) b.left() * s) - 1 + left, (LONG) std::floor((float) b.top() * s) - 1 + t,
					          (LONG) std::ceil((float) b.right() * s) + 1 + left, (LONG) std::ceil((float) b.bottom() * s) + 1 + t};

					if(!all_dirty) doc_dirty.push_back(r);
				}
			}
		}

		void view::impl::paint()
		{
			page* p = cur.get();
			if(!p || !p->m_doc) return;

			yurba::display::draw::context& dc = yurba::display::draw::device::get().thread_context();
			uint64_t start = now_us();

			float s = opt.scale;
			int height = std::max(1, opt.height);

			html::render::tile_geometry geo;
			geo.generation = dc.generation();
			geo.w = std::max(1, opt.width);
			geo.h = html::render::tile_height(s);
			geo.left = (int) std::lround(p->m_scroll_x * s);
			geo.scale = s;

			int top = (int) std::lround(p->m_scroll_y * s);

			if(geo != schedule.geometry()) reset_tiles(geo);

			if(shown_valid && top != shown_top)
			{
				damage_fixed_boxes(p, top, geo.left);
				moved = true;
			}

			shown_top = top;
			shown_valid = true;

			if(opt.raster_thread && !raster)
			{
				raster = std::make_unique<html::render::raster_worker>(scene, fonts, yurba::display::draw::alpha::premultiplied);
				if(!raster->start()) raster.reset();
			}

			if(all_dirty)
				schedule.damage_all();
			else
				for(const RECT& d : doc_dirty)
					schedule.damage(d);

			doc_dirty.clear();
			all_dirty = false;

			int doc_h = std::max(height, (int) std::ceil((float) p->m_doc->height() * s));
			int lo = top;
			int hi = top + height;
			int pre_lo = std::max(0, lo - height);
			int pre_hi = std::max(hi, std::min(doc_h, hi + 2 * height));

			schedule.forget(lo - 2 * height, hi + 3 * height, std::max(doc_h, hi));

			{
				std::lock_guard<std::mutex> guard(scene->lock);
				auto& tiles = scene->tiles;
				for(auto it = tiles.begin(); it != tiles.end();)
				{
					if(!schedule.kept(it->y))
						it = tiles.erase(it);
					else
						++it;
				}
			}

			// The last paint's visible tiles are still being drawn: this paint waits (what changed stays in the schedule), else
			// its jobs would replace some of that group's, and a frame would show tiles of two paints.
			if(raster)
			{
				for(int y = lo / geo.h * geo.h; y < hi; y += geo.h)
				{
					if(raster->pending(y)) return;
				}
			}

			ULONGLONG now_ms = GetTickCount64();
			auto todo = schedule.plan(pre_lo, pre_hi, lo, hi, now_ms,
			                          [&](int y, bool visible) { return !tile_present(y) && (visible || !raster || !raster->pending(y)); });

			draw_tiles(p, geo, todo, top, start, now_ms);
		}

		void view::impl::draw_tiles(page* p, const html::render::tile_geometry& geo,
		                            const std::vector<html::render::tile_schedule::work>& todo, int top, uint64_t start, ULONGLONG now_ms)
		{
			yurba::display::draw::context& dc = yurba::display::draw::device::get().thread_context();

			RECT full = geo.full();
			int last_y = INT_MIN;
			bool tile_done = false;

			// One paint's jobs go to the raster thread as one group, whose visible tiles are shown at once. Posted one by one, a
			// frame could show the top of the view in the new state and the bottom in the old one (a menu opening in two halves).
			std::vector<html::render::raster_worker::job> jobs;
			const uint64_t group = ++tile_group;

			auto in_jobs = [&](int y)
			{
				for(const auto& j : jobs)
					if(j.y == y) return true;

				return false;
			};

			for(const auto& w : todo)
			{
				if(w.y != last_y)
				{
					if(!w.visible && now_us() - start > 3000) break;

					last_y = w.y;
					tile_done = false;
				}
				else if(tile_done)
				{
					continue;
				}

				html::render::tile_part part;
				part.y = w.y;
				part.area = w.area;
				part.view_top = top;

				bool present = tile_present(w.y);
				if(!present) part.area = full;

				bool posted = false;
				if(raster && (present || !w.visible) && schedule.may_record(w.y, now_ms))
				{
					auto list = html::render::record_tile(*p->m_doc, geo, part);
					bool replayable = list && list->replayable();
					schedule.recorded(w.y, replayable, now_ms);

					if(replayable)
					{
						if(EqualRect(&part.area, &full)) tile_done = true;

						html::render::raster_worker::job j;
						j.geometry = geo;
						j.y = w.y;
						j.area = part.area;
						j.full = EqualRect(&part.area, &full) != FALSE;
						j.visible = w.visible;
						j.group = group;
						j.seq = ++tile_seq;
						j.list = std::move(list);
						j.page = p;
						j.clear = clear_color();

						jobs.push_back(std::move(j));
						posted = true;
					}
				}

				if(!posted)
				{
					// a pending job would be lost under the newer drawing
					if(raster && (raster->pending(w.y) || in_jobs(w.y))) part.area = full;

					if(EqualRect(&part.area, &full)) tile_done = true;

					if(!html::render::draw_tile_here(*scene, pool, dc, *p->m_doc, geo, part, ++tile_seq, clear_color()))
					{
						damage_all();
						break;
					}
				}

				schedule.drawn(w.y, now_ms);
			}

			if(raster) raster->post(std::move(jobs));
		}

		void view::impl::add_damage(std::vector<RECT>& damage, RECT r)
		{
			auto area = [](const RECT& x)
			{
				return (double) (x.right - x.left) * (x.bottom - x.top);
			};

			for(bool merged = true; merged;)
			{
				merged = false;
				for(auto it = damage.begin(); it != damage.end(); ++it)
				{
					RECT u;
					UnionRect(&u, &*it, &r);

					if(area(u) <= (area(*it) + area(r)) * 1.5 + 4096)
					{
						r = u;
						damage.erase(it);
						merged = true;
						break;
					}
				}
			}

			damage.push_back(r);

			if(damage.size() > 8)
			{
				RECT u = damage[0];
				for(const RECT& d : damage)
					UnionRect(&u, &u, &d);

				damage.assign(1, u);
			}
		}

		void view::impl::take_changes()
		{
			std::vector<RECT> changed;
			{
				// not between two tiles of a group: the frame would redraw one of them only
				std::lock_guard<std::mutex> whole(scene->group_lock);
				std::lock_guard<std::mutex> guard(scene->lock);
				changed.swap(scene->changed);
			}

			for(const RECT& r : changed)
			{
				add_damage(out_shared.damage, r);
				add_damage(out_mem.damage, r);
				add_damage(out_fallback.damage, r);
				add_damage(out_direct.damage, r);
				add_damage(out_frame[0].damage, r);
				add_damage(out_frame[1].damage, r);
				add_damage(out_picture.damage, r);
			}

			moved = false;
		}

		std::vector<RECT> view::impl::damage_of(output& o, int w, int h)
		{
			RECT all = {0, 0, w, h};
			std::vector<RECT> parts;
			if(o.full || o.top != shown_top || o.left != schedule.geometry().left || o.w != w || o.h != h)
			{
				o.full = false;
				o.top = shown_top;
				o.left = schedule.geometry().left;
				o.w = w;
				o.h = h;
				o.damage.clear();
				parts.push_back(all);
				return parts;
			}

			for(RECT d : o.damage)
			{
				RECT x;
				OffsetRect(&d, -schedule.geometry().left, -shown_top);

				if(IntersectRect(&x, &d, &all)) parts.push_back(x);
			}

			o.damage.clear();
			return parts;
		}

		bool view::impl::compose(yurba::display::draw::bitmap& target, const std::vector<RECT>& parts)
		{
			if(parts.empty()) return true;

			yurba::display::draw::context& dc = yurba::display::draw::device::get().thread_context();

			dc.set_target(&target);
			dc.begin_draw();
			dc.set_transform({});

			bool drawn;
			{
				// EndDraw under the lock: a tile drawn here must not return to a pool
				std::lock_guard<std::mutex> whole(scene->group_lock);
				std::lock_guard<std::mutex> guard(scene->lock);
				for(const RECT& area : parts)
				{
					const yurba::display::draw::rect a = {(float) area.left, (float) area.top, (float) area.right, (float) area.bottom};

					dc.push_clip(a, true);
					dc.clear(clear_color());

					for(const auto& t : scene->tiles)
					{
						if(!t.bmp) continue;

						float y = (float) (t.y - shown_top);
						const yurba::display::draw::rect dst = {0, y, (float) scene->tile_w, y + (float) scene->tile_h};

						if(dst.bottom <= a.top || dst.top >= a.bottom) continue;

						dc.draw_bitmap(*t.bmp, dst, 1, yurba::display::draw::interpolation::nearest);
					}

					if(auto b = dt->get(); b && b->has_overlay())
						b->draw_overlay(dc, opt.scale, (int) schedule.geometry().left, (int) shown_top, (float) target.width(),
						                (float) target.height());

					dc.pop_clip();
				}

				drawn = dc.end_draw();
			}

			dc.set_target(nullptr);
			return drawn;
		}

		bool view::impl::ensure_shared(int w, int h)
		{
			yurba::display::draw::device& g = yurba::display::draw::device::get();
			if(shared && shared->w == w && shared->h == h && shared->generation == g.generation()) return true;

			shared.reset(new target);

			out_shared.full = true;
			game_tex_tag = next_game_tex_tag();

			ComPtr<ID3D11Device> dev = yurba::display::frame_device();
			if(!dev) return false;

			D3D11_TEXTURE2D_DESC d = {};
			d.Width = w;
			d.Height = h;
			d.MipLevels = 1;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			d.SampleDesc.Count = 1;
			d.Usage = D3D11_USAGE_DEFAULT;
			d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

			if(FAILED(dev->CreateTexture2D(&d, nullptr, &shared->tex))) return false;

			shared->tex.As(&shared->mutex);

			ComPtr<IDXGIResource1> res;
			if(SUCCEEDED(shared->tex.As(&res)))
				res->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared->handle);

			yurba::display::draw::bitmap_options props = target_options();
			props.cannot_draw = true;

			shared->bitmap = yurba::display::draw::device::get().thread_context().create_bitmap(shared->tex.Get(), props);
			if(!shared->bitmap) return false;

			shared->w = w;
			shared->h = h;
			shared->generation = g.generation();

			return shared->mutex && shared->handle;
		}

		bool view::impl::ensure_memory(int w, int h)
		{
			yurba::display::draw::device& g = yurba::display::draw::device::get();
			if(mem_target && mem_w == w && mem_h == h && mem_generation == g.generation()) return true;

			yurba::display::draw::context& dc = g.thread_context();

			out_mem.full = out_fallback.full = true;
			mem_target.reset();
			mem_read.reset();

			yurba::display::draw::bitmap_options read = target_options();
			read.target = false;
			read.cpu_read = true;

			if(!(mem_target = dc.create_bitmap(w, h, target_options())) || !(mem_read = dc.create_bitmap(w, h, read))) return false;

			mem_w = w;
			mem_h = h;
			mem_generation = g.generation();

			return true;
		}

		bool view::impl::render_memory(void* bgra, int stride, std::vector<rect>* changed, output& o)
		{
			int w = std::max(1, opt.width);
			int h = std::max(1, opt.height);

			if(!bgra || stride < w * 4 || !ensure_memory(w, h)) return false;

			take_changes();

			std::vector<RECT> parts = damage_of(o, w, h);
			if(!compose(*mem_target, parts))
			{
				o.full = true;
				return false;
			}

			std::vector<RECT> copies = changed ? parts : std::vector<RECT>{RECT{0, 0, w, h}};

			if(changed)
			{
				changed->clear();
				for(const RECT& c : copies)
					changed->push_back(rect{c.left, c.top, c.right - c.left, c.bottom - c.top});
			}

			if(copies.empty()) return true;

			for(const RECT& c : copies)
			{
				const yurba::display::draw::point origin = {(float) c.left, (float) c.top};
				const yurba::display::draw::rect from = {(float) c.left, (float) c.top, (float) c.right, (float) c.bottom};

				if(!mem_read->copy_from(&origin, *mem_target, &from))
				{
					o.full = true;
					return false;
				}
			}

			uint32_t pitch = 0;
			const uint8_t* mapped = mem_read->map(pitch);

			if(!mapped)
			{
				o.full = true;
				return false;
			}

			for(const RECT& c : copies)
			{
				size_t row = (size_t) (c.right - c.left) * 4;
				for(int y = c.top; y < c.bottom; y++)
				{
					uint8_t* dst = (uint8_t*) bgra + (size_t) y * stride + (size_t) c.left * 4;
					memcpy(dst, mapped + (size_t) y * pitch + (size_t) c.left * 4, row);

					if(!opt.transparent)
						for(int x = 0; x < c.right - c.left; x++)
							dst[x * 4 + 3] = 0xFF;
				}
			}

			mem_read->unmap();

			return true;
		}

		bool view::impl::wrap_direct(ID3D11Texture2D* game_tex, const ComPtr<ID3D11Device>& game_dev, const D3D11_TEXTURE2D_DESC& td,
		                             int vw, int vh)
		{
			yurba::display::draw::device& g = yurba::display::draw::device::get();

			if(game_dev == yurba::display::frame_device() && (int) td.Width >= vw && (int) td.Height >= vh &&
			   td.Format == DXGI_FORMAT_B8G8R8A8_UNORM && (td.BindFlags & D3D11_BIND_RENDER_TARGET) && td.SampleDesc.Count == 1)
			{
				// tried once per texture: one Direct2D can't draw into goes the shared way
				if(direct_tex != game_tex || direct_generation != g.generation())
				{
					direct_tex = game_tex;
					direct_generation = g.generation();

					yurba::display::draw::bitmap_options props = target_options();
					props.cannot_draw = true;
					direct_bitmap = yurba::display::draw::device::get().thread_context().create_bitmap(game_tex, props);

					if(direct_bitmap) out_direct.full = true;
				}
			}
			else if(direct_tex)
			{
				// a texture of another device now: the old one is not kept alive
				direct_bitmap.reset();
				direct_tex = nullptr;
			}

			return direct_bitmap && direct_tex == game_tex;
		}

		void view::impl::open_shared(const ComPtr<ID3D11Device>& game_dev)
		{
			shared->game_device = game_dev;
			shared->game_tex.Reset();
			shared->game_mutex.Reset();

			ComPtr<ID3D11Device1> dev1;
			if(SUCCEEDED(game_dev.As(&dev1))) dev1->OpenSharedResource1(shared->handle, IID_PPV_ARGS(&shared->game_tex));

			if(shared->game_tex) shared->game_tex.As(&shared->game_mutex);
			if(!shared->game_mutex) shared->share_failed = true;
		}

		bool view::impl::render_texture(ID3D11Texture2D* game_tex)
		{
			if(!game_tex) return false;

			int vw = std::max(1, opt.width);
			int vh = std::max(1, opt.height);

			D3D11_TEXTURE2D_DESC td;
			game_tex->GetDesc(&td);

			int w = std::min(vw, (int) td.Width);
			int h = std::min(vh, (int) td.Height);

			ComPtr<ID3D11Device> game_dev;
			game_tex->GetDevice(&game_dev);

			// a removed device is let go at once: the texture opened on it would keep it alive
			if(game_dev->GetDeviceRemovedReason() != S_OK)
			{
				if(shared && shared->game_device == game_dev)
				{
					shared->game_tex.Reset();
					shared->game_mutex.Reset();
					shared->game_device.Reset();
				}

				return false;
			}

			if(wrap_direct(game_tex, game_dev, td, vw, vh))
			{
				if(!holds_picture(game_tex)) out_direct.full = true;

				take_changes();

				std::vector<RECT> parts = damage_of(out_direct, vw, vh);

				if(parts.empty()) return true;

				if(!compose(*direct_bitmap, parts))
				{
					out_direct.full = true;
					return false;
				}

				mark_picture(game_tex);
				return true;
			}

			ComPtr<ID3D11DeviceContext> ctx;
			game_dev->GetImmediateContext(&ctx);

			bool new_target = !holds_picture(game_tex);

			auto copy_parts = [&](const std::vector<RECT>& parts)
			{
				std::vector<D3D11_BOX> boxes;
				for(RECT b : new_target ? std::vector<RECT>{RECT{0, 0, vw, vh}} : parts)
				{
					b.right = std::min<LONG>(b.right, w);
					b.bottom = std::min<LONG>(b.bottom, h);

					if(b.right > b.left && b.bottom > b.top)
						boxes.push_back({(UINT) b.left, (UINT) b.top, 0, (UINT) b.right, (UINT) b.bottom, 1});
				}

				return boxes;
			};

			bool share = (!shared || !shared->share_failed) && ensure_shared(vw, vh);
			if(share)
			{
				if(shared->game_device != game_dev)
				{
					// a texture of a new device may sit at the address of the old one
					new_target = true;
					open_shared(game_dev);
				}

				if(!shared->share_failed)
				{
					take_changes();
					std::vector<RECT> parts = damage_of(out_shared, vw, vh);

					if(parts.empty() && !new_target) return true;

					if(shared->mutex->AcquireSync(0, 1000) != S_OK)
					{
						out_shared.full = true;
						return false;
					}

					bool ok = compose(*shared->bitmap, parts);
					shared->mutex->ReleaseSync(1);

					if(!ok)
					{
						out_shared.full = true;
						return false;
					}

					if(shared->game_mutex->AcquireSync(1, 1000) != S_OK)
					{
						out_shared.full = true;
						return false;
					}

					for(const D3D11_BOX& b : copy_parts(parts))
						ctx->CopySubresourceRegion(game_tex, 0, b.left, b.top, 0, shared->game_tex.Get(), 0, &b);

					shared->game_mutex->ReleaseSync(0);

					if(new_target) mark_picture(game_tex);

					return true;
				}
			}

			int stride = vw * 4;

			if(fallback.size() != (size_t) stride * vh)
			{
				fallback.assign((size_t) stride * vh, 0);
				out_fallback.full = true;
			}

			std::vector<rect> changed;
			if(!render_memory(fallback.data(), stride, &changed, out_fallback)) return false;

			std::vector<RECT> parts;
			for(const rect& c : changed)
				parts.push_back(RECT{c.x, c.y, c.x + c.width, c.y + c.height});

			for(const D3D11_BOX& b : copy_parts(parts))
			{
				ctx->UpdateSubresource(game_tex, 0, &b, fallback.data() + (size_t) b.top * stride + (size_t) b.left * 4, stride, 0);
			}

			if(new_target) mark_picture(game_tex);
			return true;
		}

		bool view::impl::ensure_frames(int w, int h)
		{
			static std::atomic<uint64_t> ids{0};

			yurba::display::draw::device& g = yurba::display::draw::device::get();
			if(frames && frames->w == w && frames->h == h && frames->device_generation == g.generation()) return true;

			frames.reset();
			out_frame[0].full = out_frame[1].full = true;

			if(frames_unsupported) return false;

			ComPtr<ID3D11Device> dev = yurba::display::frame_device();
			if(!dev) return false;

			yurba::display::draw::context& dc = yurba::display::draw::device::get().thread_context();

			ComPtr<ID3D11Device5> dev5;
			if(FAILED(dev.As(&dev5)))
			{
				frames_unsupported = true;
				return false;
			}

			std::unique_ptr<frame_set> f(new frame_set);

			D3D11_TEXTURE2D_DESC d = {};
			d.Width = w;
			d.Height = h;
			d.MipLevels = 1;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			d.SampleDesc.Count = 1;
			d.Usage = D3D11_USAGE_DEFAULT;
			d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;

			yurba::display::draw::bitmap_options props = target_options();
			props.cannot_draw = true;

			for(int i = 0; i < 2; i++)
			{
				ComPtr<IDXGIResource1> res;
				if(FAILED(dev->CreateTexture2D(&d, nullptr, &f->tex[i])) || FAILED(f->tex[i].As(&res)) ||
				   FAILED(
					   res->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &f->handle[i])) ||
				   !(f->bitmap[i] = dc.create_bitmap(f->tex[i].Get(), props)))
				{
					return false;
				}
			}

			if(FAILED(dev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f->ready))) ||
			   FAILED(dev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f->release))) ||
			   FAILED(f->ready->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &f->ready_handle)) ||
			   FAILED(f->release->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &f->release_handle)))
			{
				return false;
			}

			f->w = w;
			f->h = h;
			f->device_generation = g.generation();
			f->id = ++ids;

			frames = std::move(f);

			return true;
		}

		std::shared_ptr<yurba::display::gpu::texture> view::impl::picture()
		{
			namespace draw = yurba::display::draw;
			draw::device& g = draw::device::get();
			const int w = std::max(1, opt.width);
			const int h = std::max(1, opt.height);

			if(!own_picture || own_picture->w != w || own_picture->h != h || own_picture->generation != g.generation())
			{
				auto made = std::make_unique<picture_set>();
				made->generation = g.generation();
				made->w = w;
				made->h = h;

				made->shown = g.create_shared_picture(w, h);
				if(made->shown) made->drawn = g.thread_context().create_bitmap(w, h, target_options());

				own_picture.reset();

				if(!made->drawn) return nullptr;

				own_picture = std::move(made);

				out_picture.full = true;
			}

			take_changes();
			picture_set& p = *own_picture;

			if(stale(out_picture, w, h))
			{
				const std::vector<RECT> parts = damage_of(out_picture, w, h);

				std::vector<draw::rect> areas;
				for(const RECT& r : parts)
					areas.push_back({(float) r.left, (float) r.top, (float) r.right, (float) r.bottom});

				if(!compose(*p.drawn, parts) || !p.shown->update(*p.drawn, areas))
					out_picture.full = true;
				else
					p.complete = true;
			}

			return p.complete ? p.shown->texture() : nullptr;
		}

		void view::impl::describe(shared_frame& out)
		{
			out = shared_frame();

			if(!frames) return;

			out.texture[0] = frames->handle[0];
			out.texture[1] = frames->handle[1];
			out.ready_fence = frames->ready_handle;
			out.release_fence = frames->release_handle;

			out.index = std::max(0, frames->newest);
			out.ready = frames->newest >= 0 ? frames->value_of[frames->newest] : 0;
			out.width = frames->w;
			out.height = frames->h;
			out.generation = frames->id;
		}

		bool view::impl::render_shared(shared_frame& out)
		{
			int w = std::max(1, opt.width);
			int h = std::max(1, opt.height);

			if(!ensure_frames(w, h))
			{
				out = shared_frame();
				return false;
			}

			take_changes();

			frame_set& f = *frames;

			if(f.newest >= 0 && !stale(out_frame[f.newest], w, h))
			{
				describe(out);
				return false;
			}

			// the game reads the other texture until it releases the newest picture
			if(f.newest >= 0 && f.release->GetCompletedValue() < f.value_of[f.newest])
			{
				describe(out);
				return false;
			}

			int next = f.newest < 0 ? 0 : 1 - f.newest;

			std::vector<RECT> parts = damage_of(out_frame[next], w, h);

			if(!compose(*f.bitmap[next], parts))
			{
				out_frame[next].full = true;
				describe(out);
				return false;
			}

			// the fence follows the drawing's work on the immediate context
			yurba::display::draw::device& g = yurba::display::draw::device::get();

			ComPtr<ID3D11Device> dev = yurba::display::frame_device();
			ComPtr<ID3D11DeviceContext> ctx;
			ComPtr<ID3D11DeviceContext4> ctx4;

			if(dev) dev->GetImmediateContext(&ctx);

			if(!ctx || FAILED(ctx.As(&ctx4)))
			{
				out_frame[next].full = true;
				describe(out);
				return false;
			}

			{
				yurba::display::draw::device_lock lock;
				ctx4->Signal(f.ready.Get(), ++f.ready_value);
				ctx4->Flush();
			}

			f.value_of[next] = f.ready_value;
			f.newest = next;

			describe(out);
			return true;
		}
	} // namespace embed
} // namespace yurba
