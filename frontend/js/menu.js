/**
 * Menu, Search, Category Filter, and HTML5 Drag-and-Drop Cart Ordering
 */
const MenuApp = (() => {
  let categories = [];
  let products = [];
  let cartState = null;
  let activeCategoryId = 0;
  let vegFilter = ''; // '', '1', '0'
  let searchTerm = '';

  function renderCategories() {
    const container = document.getElementById('categoryPills');
    if (!container) return;

    let html = `
      <button class="cat-pill ${activeCategoryId === 0 ? 'active' : ''}" data-cat-id="0">
        <i class="bi bi-grid-fill"></i> All Items
      </button>
    `;
    categories.forEach(cat => {
      const active = activeCategoryId === cat.id ? 'active' : '';
      html += `
        <button class="cat-pill ${active}" data-cat-id="${cat.id}">
          <i class="bi ${API.escapeHtml(cat.icon || 'bi-tag')}"></i>
          ${API.escapeHtml(cat.name)}
          <span class="badge rounded-pill ${active ? 'bg-white text-dark' : 'bg-light text-secondary'} ms-1">${cat.product_count || 0}</span>
        </button>
      `;
    });
    container.innerHTML = html;

    container.querySelectorAll('.cat-pill').forEach(btn => {
      btn.addEventListener('click', () => {
        activeCategoryId = Number(btn.dataset.catId);
        renderCategories();
        loadProducts();
      });
    });
  }

  function productCardHtml(p, isFeaturedSection = false) {
    const avail = Boolean(p.is_available && p.stock_qty > 0);
    const dietCls = p.is_veg ? 'veg' : 'nonveg';
    const dietLabel = p.is_veg ? 'Veg' : 'Non-Veg';
    const stockText = !p.is_available || p.stock_qty <= 0
      ? '<span class="badge bg-danger-subtle text-danger">Out of Stock</span>'
      : p.stock_qty <= (p.low_stock_threshold || 5)
        ? `<span class="badge bg-warning-subtle text-warning-emphasis">Only ${p.stock_qty} left</span>`
        : `<span class="badge bg-success-subtle text-success">${p.stock_qty} available</span>`;

    return `
      <div class="col">
        <div class="product-card ${avail ? '' : 'unavailable'}"
             draggable="${avail ? 'true' : 'false'}"
             data-product-id="${p.id}"
             data-product-img="${API.escapeHtml(p.image_url)}">
          <div class="product-img-wrap">
            <img src="${API.escapeHtml(p.image_url)}" alt="${API.escapeHtml(p.name)}" loading="lazy">
            ${p.is_featured ? '<span class="featured-badge"><i class="bi bi-fire me-1"></i>Featured</span>' : ''}
            ${avail ? '<span class="drag-hint-badge d-none d-lg-inline-block"><i class="bi bi-arrows-move me-1"></i>Drag to Cart</span>' : ''}
          </div>
          <div class="p-3 d-flex flex-column flex-grow-1">
            <div class="d-flex align-items-center justify-content-between mb-1">
              <div class="d-flex align-items-center gap-2">
                <span class="diet-icon ${dietCls}" title="${dietLabel}"></span>
                <small class="text-muted fw-semibold">${API.escapeHtml(p.category_name)}</small>
              </div>
              ${stockText}
            </div>
            <h6 class="fw-bold mb-1">${API.escapeHtml(p.name)}</h6>
            <p class="text-muted small mb-3 flex-grow-1" style="line-height:1.4;">${API.escapeHtml(p.description)}</p>
            <div class="d-flex align-items-center justify-content-between pt-2 border-top">
              <div class="fs-5 fw-extrabold text-dark">${API.formatINR(p.price)}</div>
              <button class="btn btn-sm ${avail ? 'btn-brand' : 'btn-secondary'} rounded-pill px-3 btn-add-cart"
                      data-product-id="${p.id}" ${avail ? '' : 'disabled'}>
                <i class="bi bi-cart-plus me-1"></i>${avail ? 'Add' : 'Unavailable'}
              </button>
            </div>
          </div>
        </div>
      </div>
    `;
  }

  function bindProductInteractions(scopeEl) {
    if (!scopeEl) return;

    scopeEl.querySelectorAll('.product-card[draggable="true"]').forEach(card => {
      card.addEventListener('dragstart', (e) => {
        const pid = card.dataset.productId;
        e.dataTransfer.setData('text/plain', pid);
        e.dataTransfer.effectAllowed = 'copy';
        card.classList.add('dragging');
      });
      card.addEventListener('dragend', () => {
        card.classList.remove('dragging');
        const dz = document.getElementById('cartDropZone');
        if (dz) dz.classList.remove('drag-over');
      });
    });

    scopeEl.querySelectorAll('.btn-add-cart').forEach(btn => {
      btn.addEventListener('click', async (e) => {
        const pid = Number(btn.dataset.productId);
        const card = btn.closest('.product-card');
        await addToCart(pid, card);
      });
    });
  }

  function animateFlyToCart(sourceCard) {
    const dropZone = document.getElementById('cartDropZone');
    if (!sourceCard || !dropZone) return;
    const imgSrc = sourceCard.dataset.productImg;
    const srcRect = sourceCard.getBoundingClientRect();
    const dstRect = dropZone.getBoundingClientRect();
    if (!imgSrc || dstRect.width === 0) return;

    const ghost = document.createElement('img');
    ghost.src = imgSrc;
    ghost.className = 'fly-ghost';
    ghost.style.left = `${srcRect.left + srcRect.width / 2 - 28}px`;
    ghost.style.top = `${srcRect.top + 40}px`;
    document.body.appendChild(ghost);

    requestAnimationFrame(() => {
      ghost.style.left = `${dstRect.left + dstRect.width / 2 - 20}px`;
      ghost.style.top = `${dstRect.top + 30}px`;
      ghost.style.transform = 'scale(0.35)';
      ghost.style.opacity = '0.2';
    });

    setTimeout(() => ghost.remove(), 600);
  }

  function triggerCartDropAnimation() {
    const dz = document.getElementById('cartDropZone');
    if (!dz) return;
    dz.classList.remove('item-dropped');
    void dz.offsetWidth;
    dz.classList.add('item-dropped');
  }

  async function addToCart(productId, sourceCard = null) {
    try {
      if (sourceCard) animateFlyToCart(sourceCard);
      cartState = await API.request('/api/cart/add', {
        method: 'POST',
        body: JSON.stringify({ product_id: productId, quantity: 1 })
      });
      renderCartSidebar();
      triggerCartDropAnimation();
      App.showToast('Added to your cart!');
    } catch (err) {
      App.showToast(err.message, 'danger');
    }
  }

  async function updateCartQty(productId, newQty) {
    try {
      cartState = await API.request('/api/cart/update', {
        method: 'PUT',
        body: JSON.stringify({ product_id: productId, quantity: newQty })
      });
      renderCartSidebar();
    } catch (err) {
      App.showToast(err.message, 'danger');
    }
  }

  async function removeCartItem(productId) {
    try {
      cartState = await API.request(`/api/cart/remove?product_id=${productId}`, {
        method: 'DELETE'
      });
      renderCartSidebar();
    } catch (err) {
      App.showToast(err.message, 'danger');
    }
  }

  function renderCartSidebar() {
    const itemsEl = document.getElementById('cartDropItems');
    const summaryEl = document.getElementById('cartDropSummary');
    const countBadge = document.getElementById('cartCountBadge');
    const mobileBar = document.getElementById('mobileCartBar');
    const mobileSummary = document.getElementById('mobileCartSummary');

    const count = cartState ? cartState.item_count : 0;
    App.updateNavCartCount(count);
    if (countBadge) countBadge.textContent = `${count} item${count === 1 ? '' : 's'}`;

    if (mobileBar && mobileSummary) {
      if (count > 0) {
        mobileBar.classList.add('has-items');
        mobileSummary.textContent = `${count} item${count === 1 ? '' : 's'} • ${API.formatINR(cartState.grand_total)}`;
      } else {
        mobileBar.classList.remove('has-items');
      }
    }

    if (!itemsEl || !summaryEl) return;

    if (!cartState || !cartState.items || cartState.items.length === 0) {
      itemsEl.innerHTML = `
        <div class="text-center py-4 text-muted">
          <i class="bi bi-bag-plus display-5 text-warning d-block mb-2"></i>
          <div class="fw-semibold">Your cart is empty</div>
          <small>Drag any food card here or click <strong>+ Add</strong></small>
        </div>
      `;
      summaryEl.innerHTML = '';
      return;
    }

    itemsEl.innerHTML = cartState.items.map(it => `
      <div class="cart-item-row">
        <img src="${API.escapeHtml(it.image_url)}" class="cart-item-thumb" alt="${API.escapeHtml(it.name)}">
        <div class="flex-grow-1 min-w-0">
          <div class="fw-bold small text-truncate">${API.escapeHtml(it.name)}</div>
          <div class="text-muted" style="font-size:0.78rem;">${API.formatINR(it.price)} × ${it.quantity} = <strong>${API.formatINR(it.line_total)}</strong></div>
        </div>
        <div class="d-flex align-items-center gap-1">
          <button class="btn btn-outline-secondary btn-sm px-2 py-0 btn-qty-dec" data-pid="${it.product_id}" data-qty="${it.quantity - 1}">−</button>
          <span class="fw-bold small px-1">${it.quantity}</span>
          <button class="btn btn-outline-secondary btn-sm px-2 py-0 btn-qty-inc" data-pid="${it.product_id}" data-qty="${it.quantity + 1}">+</button>
          <button class="btn btn-link text-danger btn-sm p-1 btn-qty-rem" data-pid="${it.product_id}" title="Remove">
            <i class="bi bi-trash"></i>
          </button>
        </div>
      </div>
    `).join('');

    itemsEl.querySelectorAll('.btn-qty-dec, .btn-qty-inc').forEach(b => {
      b.addEventListener('click', () => updateCartQty(Number(b.dataset.pid), Number(b.dataset.qty)));
    });
    itemsEl.querySelectorAll('.btn-qty-rem').forEach(b => {
      b.addEventListener('click', () => removeCartItem(Number(b.dataset.pid)));
    });

    summaryEl.innerHTML = `
      <div class="pt-3 mt-auto">
        <div class="d-flex justify-content-between small text-muted mb-1">
          <span>Subtotal</span><span>${API.formatINR(cartState.subtotal)}</span>
        </div>
        <div class="d-flex justify-content-between small text-muted mb-2">
          <span>GST (${cartState.tax_rate}%)</span><span>${API.formatINR(cartState.tax_amount)}</span>
        </div>
        <div class="d-flex justify-content-between fw-bold fs-5 border-top pt-2 mb-3">
          <span>Total</span><span class="text-brand">${API.formatINR(cartState.grand_total)}</span>
        </div>
        <div class="d-grid gap-2">
          <a href="/checkout.html" class="btn btn-brand rounded-pill">
            Proceed to Checkout <i class="bi bi-arrow-right ms-1"></i>
          </a>
          <a href="/cart.html" class="btn btn-outline-secondary btn-sm rounded-pill">
            View Full Cart & Apply Coupon
          </a>
        </div>
      </div>
    `;
  }

  function setupDropZone() {
    const dz = document.getElementById('cartDropZone');
    if (!dz) return;

    let dragDepth = 0;
    dz.addEventListener('dragenter', (e) => {
      e.preventDefault();
      dragDepth++;
      dz.classList.add('drag-over');
    });
    dz.addEventListener('dragover', (e) => {
      e.preventDefault();
      e.dataTransfer.dropEffect = 'copy';
      dz.classList.add('drag-over');
    });
    dz.addEventListener('dragleave', () => {
      dragDepth = Math.max(0, dragDepth - 1);
      if (dragDepth === 0) dz.classList.remove('drag-over');
    });
    dz.addEventListener('drop', async (e) => {
      e.preventDefault();
      dragDepth = 0;
      dz.classList.remove('drag-over');
      const pid = Number(e.dataTransfer.getData('text/plain'));
      if (pid > 0) {
        await addToCart(pid);
      }
    });
  }

  async function loadCategories() {
    categories = await API.request('/api/categories');
    renderCategories();
  }

  async function loadProducts() {
    const grid = document.getElementById('menuGrid');
    const featuredGrid = document.getElementById('featuredGrid');

    const params = new URLSearchParams();
    params.set('include_unavailable', '1');
    if (activeCategoryId > 0) params.set('category_id', String(activeCategoryId));
    if (vegFilter !== '') params.set('veg', vegFilter);
    if (searchTerm.trim()) params.set('search', searchTerm.trim());

    products = await API.request(`/api/products?${params.toString()}`);

    if (grid) {
      if (products.length === 0) {
        grid.innerHTML = `
          <div class="col-12 text-center py-5 text-muted">
            <i class="bi bi-search display-4 d-block mb-2"></i>
            <h5>No dishes match your filter</h5>
            <p class="small">Try clearing your search or selecting another category.</p>
          </div>
        `;
      } else {
        grid.innerHTML = products.map(p => productCardHtml(p)).join('');
        bindProductInteractions(grid);
      }
    }

    if (featuredGrid) {
      const featured = products.filter(p => p.is_featured && p.is_available && p.stock_qty > 0).slice(0, 4);
      const section = document.getElementById('featuredSection');
      if (featured.length > 0 && activeCategoryId === 0 && !searchTerm.trim() && vegFilter === '') {
        if (section) section.classList.remove('d-none');
        featuredGrid.innerHTML = featured.map(p => productCardHtml(p, true)).join('');
        bindProductInteractions(featuredGrid);
      } else if (section) {
        section.classList.add('d-none');
      }
    }
  }

  async function loadCart() {
    cartState = await API.request('/api/cart');
    renderCartSidebar();
  }

  function bindFilters() {
    const searchInput = document.getElementById('menuSearchInput');
    if (searchInput) {
      let timer = null;
      searchInput.addEventListener('input', () => {
        clearTimeout(timer);
        timer = setTimeout(() => {
          searchTerm = searchInput.value;
          loadProducts();
        }, 220);
      });
    }

    document.querySelectorAll('[data-veg-filter]').forEach(btn => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('[data-veg-filter]').forEach(b => b.classList.remove('active'));
        btn.classList.add('active');
        vegFilter = btn.dataset.vegFilter;
        loadProducts();
      });
    });
  }

  async function init() {
    await App.initCommon();
    setupDropZone();
    bindFilters();
    await Promise.all([loadCategories(), loadProducts(), loadCart()]);

    App.onWsEvent((msg) => {
      if (msg.event === 'catalog_updated') {
        loadCategories();
        loadProducts();
        loadCart();
      }
    });
  }

  return { init, loadProducts, loadCart };
})();
