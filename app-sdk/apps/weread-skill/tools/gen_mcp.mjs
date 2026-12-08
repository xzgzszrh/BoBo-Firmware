// Generate ../mcp.json from the WeRead Skill gateway's own API catalog ({"api_name": "/_list"} reply).
//
//   node tools/gen_mcp.mjs <path to the /_list reply JSON>
//
// One HTTP-template tool per gateway API. Tool name = api_name without the leading "/", "/" → "_"
// (/book/info → book_info, full name weread_book_info); the device relies on this rule.
// Parameters are exactly the gateway's (same names, types and required flags); optional ones the caller
// leaves out are omitted from the request body by BoBo Cloud. Descriptions and the AI-route response
// trimming live in TOOLS below; every API in the catalog must have an entry (and vice versa).
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const SKILL_VERSION = '1.0.5';
const GATEWAY = 'https://i.weread.qq.com/api/agent/gateway';
const APP = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIG = 262144; // AI-route read limit for replies that can pass 48 KB

// Descriptions follow the official skill docs (github.com/Tencent/WeChatReading/skills).
// select: AI-route trimming (paths with "*" keep the original nesting); the device passes its own select.
const TOOLS = {
  '/store/search': {
    description: '在微信读书搜索书籍、作者、书单、听书、公众号、文章或正文。用户只说书名时先调用它拿到 bookId（results[].books[].bookInfo.bookId）。scope：0=全部，10=电子书（默认），16=网文小说，14=微信听书，6=作者，12=全文，13=书单，2=公众号，4=文章。hasMore=1 时把最后一条的 searchIdx 作为 maxIdx 翻页。newRating 是百分制评分。',
    params: { scope: '搜索类型：0=全部，10=电子书（默认），16=网文小说，14=微信听书，6=作者，12=全文，13=书单，2=公众号，4=文章', maxIdx: '翻页偏移：上一页最后一条的 searchIdx，首页不传', count: '每页数量，用户没指定时不传（默认 15）' },
    response: { max_chars: 6000, max_bytes: BIG, select: ['hasMore', 'results.*.title', 'results.*.books.*.searchIdx', 'results.*.books.*.bookInfo.bookId',
      'results.*.books.*.bookInfo.title', 'results.*.books.*.bookInfo.author', 'results.*.books.*.bookInfo.category', 'results.*.books.*.newRating',
      'results.*.books.*.readingCount'] },
  },
  '/book/info': {
    description: '查询一本书的基本信息：书名、作者、译者、简介、分类、出版社、出版时间、ISBN、字数、评分（newRating 百分制，newRatingCount 评分人数）。只知道书名时先用 weread_store_search 拿到 bookId。',
    response: { max_chars: 4000 },
  },
  '/book/chapterinfo': {
    description: '获取一本书的章节目录：chapters[] 含 chapterUid（查划线、热门划线时要用）、title、level（目录层级，1 为一级）、wordCount、price（0=免费）、paid（1=已购买）。',
    response: { max_chars: 8000, max_bytes: BIG, select: ['bookId', 'chapters.*.chapterUid', 'chapters.*.chapterIdx', 'chapters.*.title', 'chapters.*.level', 'chapters.*.wordCount'] },
  },
  '/book/getprogress': {
    description: '查询我在某本书上的阅读进度：book.progress 是 0–100 的百分比整数（说的时候加“%”，1 表示 1%）；progress=100 且有 finishTime 才算读完；book.recordReadingTime 是累计阅读秒数（换算成小时分钟）；chapterUid 是当前章节，updateTime 是最后阅读时间（Unix 秒）。',
    response: { max_chars: 3000 },
  },
  '/shelf/sync': {
    description: '获取我的书架：books[]（电子书：bookId、书名、作者、readUpdateTime 最近阅读时间、finishReading 是否读完、secret 是否私密）、albums[]（有声书/专辑）、mp（文章收藏入口，非空算 1 项）、archive[]（书单）。书架总数 = books 数 + albums 数 +（mp 非空 ? 1 : 0）。书很多时结果会被截断，只含其中一部分，不要据此报总数。',
    response: { max_chars: 8000, max_bytes: BIG, select: ['bookCount', 'mp.show', 'albums.*.albumInfo.albumId', 'albums.*.albumInfo.name', 'albums.*.albumInfo.authorName',
      'archive.*.name', 'books.*.bookId', 'books.*.title', 'books.*.author', 'books.*.readUpdateTime', 'books.*.finishReading', 'books.*.secret'] },
  },
  '/readdata/detail': {
    description: '查询我的阅读统计：mode 选 weekly 本周、monthly 本月（默认）、annually 本年、overall 全部。totalReadTime 总时长（秒）、readDays 阅读天数、dayAverageReadTime 自然日日均（秒）、compare 与上期日均的比例（0.2 约增长 20%）、readLongest 读书排行（readTime 秒）、preferCategory / preferAuthor 偏好、readStat 读过 / 读完等计数、readRate 文字阅读占比（%）。时长要换算成小时分钟。',
    params: { mode: '统计维度：weekly=本周，monthly=本月（默认），annually=本年，overall=全部', baseTime: '基准时间戳（秒）：0 或不传为当前周期，传历史时间可查以前的周期' },
    response: { max_chars: 6000, max_bytes: BIG, select: ['totalReadTime', 'readDays', 'dayAverageReadTime', 'compare', 'baseTime', 'readRate', 'wrReadTime', 'wrListenTime',
      'rank.text', 'readStat', 'preferCategoryWord', 'preferTimeWord', 'authorCount', 'registTime', 'preferCategory.*.categoryTitle', 'preferCategory.*.readingTime',
      'preferAuthor.*.name', 'preferAuthor.*.readTime', 'readLongest.*.readTime', 'readLongest.*.book.bookId', 'readLongest.*.book.title', 'readLongest.*.book.author',
      'readLongest.*.albumInfo.name', 'preferTime'] },
  },
  '/user/notebooks': {
    description: '列出我记过笔记的所有书（笔记本概览）：totalBookCount、totalNoteCount；books[] 含 bookId、书名、reviewCount（想法与点评数）、noteCount（划线数）、bookmarkCount。hasMore=1 时把本页最后一本的 sort 作为 lastSort 翻页。',
    params: { lastSort: '翻页游标：上一页最后一本的 sort 值，首页不传' },
    response: { max_chars: 8000, max_bytes: BIG, select: ['totalBookCount', 'totalNoteCount', 'hasMore', 'books.*.bookId', 'books.*.book.title', 'books.*.book.author',
      'books.*.reviewCount', 'books.*.noteCount', 'books.*.bookmarkCount', 'books.*.sort'] },
  },
  '/book/bookmarklist': {
    description: '获取我在某本书里的全部划线原文：updated[] 含 markText（划线文字）、chapterUid、createTime；chapters[] 用于按章节分组。用户要看某本书的具体划线 / 笔记时调用。',
    response: { max_chars: 8000, max_bytes: BIG, select: ['book.title', 'book.author', 'chapters.*.chapterUid', 'chapters.*.title', 'updated.*.chapterUid',
      'updated.*.markText', 'updated.*.createTime'] },
  },
  '/review/list/mine': {
    description: '获取我在某本书上写的想法、章节点评和书评：reviews[].review 含 content（想法）、abstract（对应的划线原文，有则按“原文 + 想法”转述）、chapterName、star（-1 为无评分）、createTime。注意参数名是小写 bookid。hasMore=1 时把返回的 synckey 传回翻页。',
    params: { synckey: '翻页游标：上一页返回的 synckey，首页不传' },
    response: { max_chars: 8000, max_bytes: BIG, select: ['totalCount', 'hasMore', 'synckey', 'reviews.*.review.reviewId', 'reviews.*.review.chapterName',
      'reviews.*.review.abstract', 'reviews.*.review.content', 'reviews.*.review.star', 'reviews.*.review.createTime'] },
  },
  '/book/bestbookmarks': {
    description: '获取一本书的热门划线（按热度最多 20 条）：items[] 含 markText（原文）、totalCount（划线人数）、range、chapterUid。chapterUid=0 或不传为全书。返回的 range 可交给 weread_book_readreviews 看这条划线下的想法。公众号文章（MP_ 开头）没有热门划线。',
    params: { chapterUid: '章节 UID：0 或不传为全书，指定章节用 weread_book_chapterinfo 里的 chapterUid' },
    response: { max_chars: 6000, max_bytes: BIG, select: ['totalCount', 'items.*.markText', 'items.*.totalCount', 'items.*.range', 'items.*.chapterUid',
      'chapters.*.chapterUid', 'chapters.*.title'] },
  },
  '/book/underlines': {
    description: '获取某一章每条划线的热度统计（range 位置、count 划线人数、score 热度），不含划线文字；要文字用 weread_book_bestbookmarks。chapterUid 来自 weread_book_chapterinfo。',
    response: { max_chars: 4000, max_bytes: BIG, select: ['underlines.*.range', 'underlines.*.count'] },
  },
  '/book/readreviews': {
    description: '查看某些划线下其他读者的想法。reviews 是数组，每项 {"range": 划线位置如 "393-401"（来自 weread_book_bestbookmarks）, "maxIdx": 翻页偏移（首页 0）, "count": 条数（最多 20）, "synckey": 首页 0}。返回 reviews[].pageReviews[].review 含 content（想法）、abstract（原文）、author.name；某项 hasMore=1 时用它返回的 maxIdx 与 synckey 继续。',
    params: { reviews: '要查询的划线范围数组，每项 {range, maxIdx, count, synckey}' },
    schema: { reviews: { type: 'array', minItems: 1, items: { type: 'object', properties: {
      range: { type: 'string', description: '划线位置，如 "393-401"' }, maxIdx: { type: 'integer' }, count: { type: 'integer', maximum: 20 }, synckey: { type: 'integer' },
    }, required: ['range'] } } },
    response: { max_chars: 6000, max_bytes: BIG, select: ['reviews.*.range', 'reviews.*.totalCount', 'reviews.*.hasMore', 'reviews.*.maxIdx', 'reviews.*.synckey',
      'reviews.*.pageReviews.*.review.abstract', 'reviews.*.pageReviews.*.review.content', 'reviews.*.pageReviews.*.review.author.name',
      'reviews.*.pageReviews.*.likesCount'] },
  },
  '/review/list': {
    description: '获取一本书的公开点评（其他读者的书评）。reviewListType：0=全部，1=推荐，2=不行（差评），3=最新，4=一般。内容在 reviews[].review.review：content、star（20=一星…100=五星）、author.name、isFinish。reviewsCnt 是点评总数，deepVRecommendValue 是推荐值（862 即 86.2%）。reviewsHasMore=1 时把最后一条的 idx 作为 maxIdx 并带上 synckey 翻页。',
    params: { reviewListType: '筛选：0=全部，1=推荐，2=不行，3=最新，4=一般', maxIdx: '翻页偏移：上一页最后一条的 idx', synckey: '翻页游标：上一页返回的 synckey' },
    response: { max_chars: 8000, max_bytes: BIG, select: ['reviewsCnt', 'reviewsHasMore', 'synckey', 'deepVRecommendValue', 'deepVRecommendInfo.title',
      'reviews.*.idx', 'reviews.*.review.reviewId', 'reviews.*.review.review.star', 'reviews.*.review.review.content', 'reviews.*.review.review.author.name',
      'reviews.*.review.review.isFinish', 'reviews.*.review.review.createTime'] },
  },
  '/review/single': {
    description: '查看单条想法 / 点评的完整内容，含评论和点赞（reviewId 来自点评或想法列表）。',
    response: { max_chars: 6000, max_bytes: BIG },
  },
  '/book/recommend': {
    description: '获取为我个性化推荐的书（与 App「为你推荐」一致）：books[] 含 bookId、书名、作者、reason 推荐理由、newRating（百分制）、category。翻页时把最后一本的 searchIdx 作为 maxIdx。',
    params: { maxIdx: '翻页偏移：上一页最后一本的 searchIdx，首页 0' },
    response: { max_chars: 6000, max_bytes: BIG, select: ['books.*.bookId', 'books.*.title', 'books.*.author', 'books.*.category', 'books.*.reason',
      'books.*.newRating', 'books.*.searchIdx'] },
  },
  '/book/similar': {
    description: '获取与某本书相似的书（App 书籍详情页「相似推荐」）。count 和 maxIdx 必须显式传（首次 12 和 0）；翻页时 maxIdx 用最后一条的 idx，并带上返回的 booksimilar.sessionId。书在 booksimilar.books[].book.bookInfo。',
    params: { count: '每页数量，请显式传（首次 12）', maxIdx: '翻页偏移，请显式传（首次 0，之后用最后一条的 idx）', sessionId: '翻页会话 ID：首次不传，之后用返回的 booksimilar.sessionId' },
    response: { max_chars: 6000, max_bytes: BIG, select: ['booksimilar.sessionId', 'booksimilar.books.*.idx', 'booksimilar.books.*.book.bookInfo.bookId',
      'booksimilar.books.*.book.bookInfo.title', 'booksimilar.books.*.book.bookInfo.author'] },
  },
  '/discover/interact/type3': {
    description: '获取发现页的朋友在读动态（书籍卡片，按更新时间从新到旧）。hasMore=1 时把返回的 nextMaxIdx 作为 maxIdx 翻页。',
    response: { max_chars: 8000, max_bytes: BIG },
  },
};

const TYPES = { string: 'string', int: 'integer', integer: 'integer', number: 'number', bool: 'boolean', boolean: 'boolean', array: 'array', object: 'object' };

function schemaOf(api, cfg) {
  const properties = {};
  const required = [];
  for (const p of api.params ?? []) {
    const type = TYPES[p.type];
    if (!type) throw new Error(`${api.api_name}: unknown param type ${p.type}`);
    const prop = { type, description: cfg.params?.[p.name] ?? p.description, ...(cfg.schema?.[p.name] ?? {}) };
    prop.type = type;
    if (p.default !== undefined && p.default !== '') prop.default = type === 'integer' || type === 'number' ? Number(p.default) : p.default;
    properties[p.name] = prop;
    if (p.required) required.push(p.name);
  }
  for (const k of Object.keys(cfg.params ?? {})) if (!properties[k]) throw new Error(`${api.api_name}: description for unknown param ${k}`);
  return { type: 'object', properties, ...(required.length ? { required } : {}) };
}

const list = JSON.parse(readFileSync(process.argv[2], 'utf8'));
const apis = list.apis.filter(a => a.api_name !== '/_list');
const missing = apis.filter(a => !TOOLS[a.api_name]).map(a => a.api_name);
const extra = Object.keys(TOOLS).filter(n => !apis.some(a => a.api_name === n));
if (missing.length || extra.length) throw new Error(`catalog mismatch: missing ${missing.join(',')} extra ${extra.join(',')}`);

const tools = apis.map(api => {
  const cfg = TOOLS[api.api_name];
  const body = { api_name: api.api_name, skill_version: SKILL_VERSION };
  for (const p of api.params ?? []) body[p.name] = `{{args.${p.name}}}`;
  return {
    name: api.api_name.slice(1).replace(/\//g, '_'),
    description: cfg.description,
    parameters: schemaOf(api, cfg),
    request: { method: 'POST', url: GATEWAY, headers: { Authorization: 'Bearer {{state.apiKey}}' }, body },
    response: { error: { field: ['errcode', 'errCode'], ok: 0, message: ['errmsg', 'errMsg', 'message'] }, ...cfg.response },
  };
});

const mcp = { schema: 1, prefix: 'weread', requires: ['apiKey'], tools };
// One tool per line keeps the file under the store's 32 KB mcp.json limit and still diffable.
const text = `{\n  "schema": 1,\n  "prefix": "weread",\n  "requires": ["apiKey"],\n  "tools": [\n${tools.map(t => `    ${JSON.stringify(t)}`).join(',\n')}\n  ]\n}\n`;
JSON.parse(text);
writeFileSync(path.join(APP, 'mcp.json'), text);
console.log(`mcp.json: ${tools.length} tools, ${Buffer.byteLength(text)} bytes`);
for (const t of tools) console.log(`  ${mcp.prefix}_${t.name}  ${t.request.body.api_name}  (${Object.keys(t.parameters.properties).join(', ') || '-'})`);
