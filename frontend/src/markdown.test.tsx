import { afterEach, expect, it } from 'vitest';
import { cleanup, render } from '@testing-library/react';
import { Markdown } from './markdown';

afterEach(cleanup);

it('renders http(s) links as <a>, and javascript:/data: links as plain text', () => {
  const { container } = render(
    <Markdown text={'[ok](https://example.org) [x](javascript:alert(1)) [y](data:text/html,hi)'} />,
  );
  const links = [...container.querySelectorAll('a')];
  expect(links.map((a) => a.getAttribute('href'))).toEqual(['https://example.org']);
  expect(container.textContent).toContain('x');
  expect(container.textContent).toContain('y');
  expect(container.innerHTML).not.toMatch(/javascript:|data:text/);
});
